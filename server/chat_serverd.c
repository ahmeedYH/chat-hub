/* =============================================================
 *  Chat Hub – Server (chat_serverd.c)
 *
 *  Architecture:
 *    - One thread per connected client (handles recv loop)
 *    - A global client table protected by a mutex
 *    - Optional message logging to chat_history.log
 *
 *  Usage:  ./chat_serverd --port <port>
 * ============================================================= */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "../common/protocol.h"

/* ---- Configuration ---- */
#define DEFAULT_PORT    5555
#define BACKLOG         16
#define PING_INTERVAL   30   /* seconds between heartbeat pings */
#define PING_TIMEOUT    10   /* seconds to wait for pong        */
#define LOG_FILE        "chat_history.log"

/* ---- Client record ---- */
typedef struct {
    int      fd;
    char     pseudo[MAX_PSEUDO];
    time_t   connected_at;
    int      alive;          /* 1 = waiting for pong, 0 = normal */
    int      active;         /* slot in use                       */
    pthread_t thread;
} Client;

static Client   clients[MAX_CLIENTS];
static int      client_count = 0;
static pthread_mutex_t clients_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE    *log_fp = NULL;
static int      server_fd = -1;

/* ---- Logging ---- */
static void log_message(const Message *m)
{
    if (!log_fp) return;
    time_t now = time(NULL);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", localtime(&now));

    const char *type_str = (m->type == MSG_PUBLIC)  ? "PUBLIC"  :
                           (m->type == MSG_PRIVATE) ? "PRIVATE" :
                           (m->type == MSG_SYSTEM)  ? "SYSTEM"  : "OTHER";
    if (m->receiver[0])
        fprintf(log_fp, "[%s] [%s] %s -> %s : %s\n",
                ts, type_str, m->sender, m->receiver, m->body);
    else
        fprintf(log_fp, "[%s] [%s] %s : %s\n",
                ts, type_str, m->sender, m->body);
    fflush(log_fp);
}

/* ---- Send a system notification to all clients except one fd ---- */
static void broadcast_system(const char *text, int except_fd)
{
    Message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_SYSTEM;
    strncpy(m.sender, "SERVER", MAX_PSEUDO - 1);
    m.body_len = (uint16_t)strlen(text);
    strncpy(m.body, text, MAX_BODY - 1);

    pthread_mutex_lock(&clients_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].fd != except_fd)
            msg_send(clients[i].fd, &m);
    }
    pthread_mutex_unlock(&clients_lock);
    log_message(&m);
}

/* ---- Broadcast a public message to all clients except sender ---- */
static void broadcast_public(const Message *m, int sender_fd)
{
    pthread_mutex_lock(&clients_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].fd != sender_fd)
            msg_send(clients[i].fd, m);
    }
    pthread_mutex_unlock(&clients_lock);
    log_message(m);
}

/* ---- Send a private message to a specific pseudo ---- */
static int send_private(const Message *m)
{
    pthread_mutex_lock(&clients_lock);
    int found = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active &&
            strncmp(clients[i].pseudo, m->receiver, MAX_PSEUDO) == 0) {
            msg_send(clients[i].fd, m);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&clients_lock);
    log_message(m);
    return found;
}

/* ---- Build and send the user list to one client ---- */
static void send_user_list(int fd)
{
    char list[MAX_BODY] = {0};
    int  off = 0;

    pthread_mutex_lock(&clients_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active) {
            int written = snprintf(list + off, MAX_BODY - off,
                                   "%s\n", clients[i].pseudo);
            if (written < 0 || off + written >= MAX_BODY) break;
            off += written;
        }
    }
    pthread_mutex_unlock(&clients_lock);

    Message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_USERS_LIST;
    strncpy(m.sender, "SERVER", MAX_PSEUDO - 1);
    m.body_len = (uint16_t)strlen(list);
    strncpy(m.body, list, MAX_BODY - 1);
    msg_send(fd, &m);
}

/* ---- Remove a client from the table ---- */
static void remove_client(int fd)
{
    char pseudo[MAX_PSEUDO] = {0};
    pthread_mutex_lock(&clients_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].fd == fd) {
            strncpy(pseudo, clients[i].pseudo, MAX_PSEUDO - 1);
            clients[i].active = 0;
            client_count--;
            close(fd);
            break;
        }
    }
    pthread_mutex_unlock(&clients_lock);

    if (pseudo[0]) {
        char note[MAX_BODY];
        snprintf(note, sizeof(note), "%s a quitté le chat.", pseudo);
        broadcast_system(note, -1);
        printf("[INFO] %s disconnected. Clients: %d\n", pseudo, client_count);
    }
}

/* ---- Per-client thread ---- */
static void *client_thread(void *arg)
{
    int fd = *(int *)arg;
    free(arg);

    /* --- Step 1: registration handshake --- */
    Message m;
    if (msg_recv(fd, &m) < 0 || m.type != MSG_CONNECT) {
        close(fd);
        return NULL;
    }

    /* Validate pseudo */
    char pseudo[MAX_PSEUDO];
    strncpy(pseudo, m.body, MAX_PSEUDO - 1);
    pseudo[MAX_PSEUDO - 1] = '\0';

    /* Check uniqueness and register */
    Message ack;
    memset(&ack, 0, sizeof(ack));
    ack.type = MSG_CONNECT_ACK;
    strncpy(ack.sender, "SERVER", MAX_PSEUDO - 1);

    pthread_mutex_lock(&clients_lock);
    int slot = -1;
    int duplicate = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active &&
            strncmp(clients[i].pseudo, pseudo, MAX_PSEUDO) == 0) {
            duplicate = 1; break;
        }
        if (!clients[i].active && slot == -1) slot = i;
    }

    if (duplicate || slot == -1) {
        pthread_mutex_unlock(&clients_lock);
        const char *err = duplicate ? "Pseudo déjà utilisé." : "Serveur plein.";
        strncpy(ack.body, err, MAX_BODY - 1);
        ack.body_len = (uint16_t)strlen(ack.body);
        ack.type = MSG_ERROR;
        msg_send(fd, &ack);
        close(fd);
        return NULL;
    }

    clients[slot].fd           = fd;
    clients[slot].active       = 1;
    clients[slot].alive        = 0;
    clients[slot].connected_at = time(NULL);
    strncpy(clients[slot].pseudo, pseudo, MAX_PSEUDO - 1);
    client_count++;
    pthread_mutex_unlock(&clients_lock);

    /* Send ACK */
    const char *ok = "OK";
    strncpy(ack.body, ok, MAX_BODY - 1);
    ack.body_len = (uint16_t)strlen(ok);
    msg_send(fd, &ack);

    printf("[INFO] '%s' connected (fd=%d). Clients: %d\n",
           pseudo, fd, client_count);

    /* Notify others */
    char note[MAX_BODY];
    snprintf(note, sizeof(note), "%s a rejoint le chat.", pseudo);
    broadcast_system(note, fd);

    /* Send current user list to new client */
    send_user_list(fd);

    /* --- Step 2: main receive loop --- */
    while (1) {
        int r = msg_recv(fd, &m);
        if (r < 0) {
            /* connection lost / read error */
            break;
        }

        switch (m.type) {
        case MSG_PUBLIC:
            broadcast_public(&m, fd);
            /* Echo back to sender too */
            break;

        case MSG_PRIVATE: {
            int ok2 = send_private(&m);
            if (!ok2) {
                Message err;
                memset(&err, 0, sizeof(err));
                err.type = MSG_ERROR;
                strncpy(err.sender, "SERVER", MAX_PSEUDO - 1);
                const char *emsg = "Utilisateur introuvable.";
                strncpy(err.body, emsg, MAX_BODY - 1);
                err.body_len = (uint16_t)strlen(emsg);
                msg_send(fd, &err);
            }
            break;
        }

        case MSG_USERS:
            send_user_list(fd);
            break;

        case MSG_PONG:
            /* Heartbeat reply — mark client alive */
            pthread_mutex_lock(&clients_lock);
            for (int i = 0; i < MAX_CLIENTS; i++) {
                if (clients[i].active && clients[i].fd == fd) {
                    clients[i].alive = 0;
                    break;
                }
            }
            pthread_mutex_unlock(&clients_lock);
            break;

        case MSG_DISCONNECT:
            goto cleanup;

        default:
            break;
        }
    }

cleanup:
    remove_client(fd);
    return NULL;
}

/* ---- Heartbeat thread: ping all clients every PING_INTERVAL s ---- */
static void *ping_thread(void *arg)
{
    (void)arg;
    while (1) {
        sleep(PING_INTERVAL);

        Message ping;
        memset(&ping, 0, sizeof(ping));
        ping.type = MSG_PING;
        strncpy(ping.sender, "SERVER", MAX_PSEUDO - 1);
        const char *pb = "ping";
        strncpy(ping.body, pb, MAX_BODY - 1);
        ping.body_len = (uint16_t)strlen(pb);

        pthread_mutex_lock(&clients_lock);
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].active) {
                if (clients[i].alive) {
                    /* No pong received since last ping → disconnect */
                    printf("[WARN] Timeout for '%s', disconnecting.\n",
                           clients[i].pseudo);
                    shutdown(clients[i].fd, SHUT_RDWR);
                } else {
                    clients[i].alive = 1;
                    msg_send(clients[i].fd, &ping);
                }
            }
        }
        pthread_mutex_unlock(&clients_lock);
    }
    return NULL;
}

/* ---- Signal handler for clean shutdown ---- */
static void handle_sigint(int sig)
{
    (void)sig;
    printf("\n[INFO] Shutting down Chat Hub...\n");
    if (server_fd >= 0) close(server_fd);
    if (log_fp) fclose(log_fp);
    exit(0);
}

/* ---- Entry point ---- */
int main(int argc, char *argv[])
{
    int port = DEFAULT_PORT;

    for (int i = 1; i < argc - 1; i++) {
        if (strcmp(argv[i], "--port") == 0)
            port = atoi(argv[i + 1]);
    }

    signal(SIGINT,  handle_sigint);
    signal(SIGPIPE, SIG_IGN);   /* Ignore broken pipe on dead clients */

    /* Open log file */
    log_fp = fopen(LOG_FILE, "a");
    if (!log_fp) perror("[WARN] Cannot open log file");

    /* Create TCP socket */
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) { perror("socket"); return 1; }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {0};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind"); return 1;
    }
    if (listen(server_fd, BACKLOG) < 0) {
        perror("listen"); return 1;
    }

    printf("========================================\n");
    printf("  Chat Hub démarré sur le port %d\n", port);
    printf("  Historique : %s\n", LOG_FILE);
    printf("  Ctrl+C pour arrêter.\n");
    printf("========================================\n");

    /* Start heartbeat thread */
    pthread_t ping_tid;
    pthread_create(&ping_tid, NULL, ping_thread, NULL);
    pthread_detach(ping_tid);

    /* Accept loop */
    while (1) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        int cfd = accept(server_fd, (struct sockaddr *)&caddr, &clen);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            perror("accept");
            break;
        }

        int *fdp = malloc(sizeof(int));
        *fdp = cfd;
        pthread_t tid;
        pthread_create(&tid, NULL, client_thread, fdp);
        pthread_detach(tid);
    }

    close(server_fd);
    if (log_fp) fclose(log_fp);
    return 0;
}
