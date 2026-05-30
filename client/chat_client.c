/* =============================================================
 *  Chat Hub – Client (chat_client.c)
 *
 *  Architecture:
 *    - Main thread   : reads stdin and sends messages
 *    - Recv thread   : receives and displays messages from server
 *
 *  Commands:
 *    /msg <pseudo> <text>   private message
 *    /users                 list connected users
 *    /quit                  disconnect cleanly
 *    Any other text         public broadcast
 *
 *  Usage: ./chat_client --server <host> --port <port>
 * ============================================================= */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>

#include "../common/protocol.h"

/* ---- Globals ---- */
static int    server_fd   = -1;
static char   my_pseudo[MAX_PSEUDO] = {0};
static int    running     = 1;

/* ---- Timestamp helper ---- */
static void print_timestamp(void)
{
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    printf("\033[90m[%02d:%02d:%02d]\033[0m ", t->tm_hour, t->tm_min, t->tm_sec);
}

/* ---- Receive thread: display incoming messages ---- */
static void *recv_thread(void *arg)
{
    (void)arg;
    Message m;

    while (running) {
        int r = msg_recv(server_fd, &m);
        if (r < 0) {
            if (running) {
                printf("\n\033[31m[ERREUR] Connexion perdue avec le serveur.\033[0m\n");
                running = 0;
            }
            break;
        }

        /* Move cursor to start of line, clear it, print message, reprint prompt */
        printf("\r\033[K");   /* clear current input line */

        switch (m.type) {
        case MSG_PUBLIC:
            print_timestamp();
            printf("\033[1;36m%s\033[0m : %s\n", m.sender, m.body);
            break;

        case MSG_PRIVATE:
            print_timestamp();
            printf("\033[1;35m[Privé de %s]\033[0m : %s\n", m.sender, m.body);
            break;

        case MSG_SYSTEM:
            print_timestamp();
            printf("\033[33m*** %s ***\033[0m\n", m.body);
            break;

        case MSG_USERS_LIST:
            printf("\033[33m--- Utilisateurs connectés ---\033[0m\n");
            printf("%s", m.body);
            printf("\033[33m------------------------------\033[0m\n");
            break;

        case MSG_ERROR:
            print_timestamp();
            printf("\033[31m[ERREUR] %s\033[0m\n", m.body);
            break;

        case MSG_PING: {
            /* Respond with pong immediately */
            Message pong;
            memset(&pong, 0, sizeof(pong));
            pong.type = MSG_PONG;
            strncpy(pong.sender, my_pseudo, MAX_PSEUDO - 1);
            const char *pb = "pong";
            strncpy(pong.body, pb, MAX_BODY - 1);
            pong.body_len = (uint16_t)strlen(pb);
            msg_send(server_fd, &pong);
            break;
        }

        case MSG_CONNECT_ACK:
            /* handled in main before this thread starts */
            break;

        default:
            break;
        }

        /* Reprint the prompt */
        printf("\033[1;32m%s\033[0m> ", my_pseudo);
        fflush(stdout);
    }
    return NULL;
}

/* ---- Parse and send a line typed by the user ---- */
static int handle_input(const char *line)
{
    Message m;
    memset(&m, 0, sizeof(m));
    strncpy(m.sender, my_pseudo, MAX_PSEUDO - 1);

    if (strncmp(line, "/quit", 5) == 0) {
        m.type = MSG_DISCONNECT;
        const char *qb = "bye";
        strncpy(m.body, qb, MAX_BODY - 1);
        m.body_len = (uint16_t)strlen(qb);
        msg_send(server_fd, &m);
        return -1; /* signal to exit */
    }
    else if (strncmp(line, "/users", 6) == 0) {
        m.type = MSG_USERS;
        m.body_len = 0;
        msg_send(server_fd, &m);
    }
    else if (strncmp(line, "/msg ", 5) == 0) {
        /* /msg <pseudo> <text> */
        const char *rest = line + 5;
        char target[MAX_PSEUDO] = {0};
        const char *space = strchr(rest, ' ');
        if (!space) {
            printf("\033[31mUsage: /msg <pseudo> <message>\033[0m\n");
            return 0;
        }
        size_t tlen = (size_t)(space - rest);
        if (tlen >= MAX_PSEUDO) tlen = MAX_PSEUDO - 1;
        strncpy(target, rest, tlen);

        const char *text = space + 1;
        if (!*text) {
            printf("\033[31mMessage vide.\033[0m\n");
            return 0;
        }
        m.type = MSG_PRIVATE;
        strncpy(m.receiver, target, MAX_PSEUDO - 1);
        strncpy(m.body, text, MAX_BODY - 1);
        m.body_len = (uint16_t)strlen(m.body);

        /* Show locally */
        print_timestamp();
        printf("\033[1;35m[Privé → %s]\033[0m : %s\n", target, text);
        msg_send(server_fd, &m);
    }
    else if (line[0] == '/') {
        printf("\033[31mCommande inconnue. Essayez /msg /users /quit\033[0m\n");
    }
    else {
        /* Public message */
        if (!line[0]) return 0;
        m.type = MSG_PUBLIC;
        strncpy(m.body, line, MAX_BODY - 1);
        m.body_len = (uint16_t)strlen(m.body);

        /* Show locally */
        print_timestamp();
        printf("\033[1;32m%s\033[0m : %s\n", my_pseudo, line);
        msg_send(server_fd, &m);
    }
    return 0;
}

/* ---- Signal handler ---- */
static void handle_sigint(int sig)
{
    (void)sig;
    running = 0;
    if (server_fd >= 0) {
        Message m;
        memset(&m, 0, sizeof(m));
        m.type = MSG_DISCONNECT;
        strncpy(m.sender, my_pseudo, MAX_PSEUDO - 1);
        const char *qb = "bye";
        strncpy(m.body, qb, MAX_BODY - 1);
        m.body_len = (uint16_t)strlen(qb);
        msg_send(server_fd, &m);
        close(server_fd);
    }
    printf("\n[INFO] Déconnecté.\n");
    exit(0);
}

/* ---- Entry point ---- */
int main(int argc, char *argv[])
{
    const char *server_host = "localhost";
    int         server_port = 5555;

    for (int i = 1; i < argc - 1; i++) {
        if (strcmp(argv[i], "--server") == 0) server_host = argv[i + 1];
        if (strcmp(argv[i], "--port")   == 0) server_port = atoi(argv[i + 1]);
    }

    signal(SIGINT,  handle_sigint);
    signal(SIGPIPE, SIG_IGN);

    /* Resolve host */
    struct hostent *he = gethostbyname(server_host);
    if (!he) { fprintf(stderr, "Hôte introuvable: %s\n", server_host); return 1; }

    /* Connect */
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) { perror("socket"); return 1; }

    struct sockaddr_in saddr = {0};
    saddr.sin_family = AF_INET;
    saddr.sin_port   = htons(server_port);
    memcpy(&saddr.sin_addr, he->h_addr_list[0], he->h_length);

    if (connect(server_fd, (struct sockaddr *)&saddr, sizeof(saddr)) < 0) {
        perror("connect"); return 1;
    }

    printf("========================================\n");
    printf("  Chat Hub Client\n");
    printf("  Serveur : %s:%d\n", server_host, server_port);
    printf("========================================\n");

    /* Ask for pseudo */
    while (1) {
        printf("Pseudo : ");
        fflush(stdout);
        if (!fgets(my_pseudo, MAX_PSEUDO, stdin)) return 1;
        my_pseudo[strcspn(my_pseudo, "\n")] = '\0';
        if (strlen(my_pseudo) < 2) {
            printf("Pseudo trop court (min 2 caractères).\n");
            continue;
        }
        break;
    }

    /* Send CONNECT message */
    Message m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_CONNECT;
    strncpy(m.sender, my_pseudo, MAX_PSEUDO - 1);
    strncpy(m.body,   my_pseudo, MAX_BODY   - 1);
    m.body_len = (uint16_t)strlen(m.body);
    msg_send(server_fd, &m);

    /* Wait for ACK */
    Message ack;
    if (msg_recv(server_fd, &ack) < 0) {
        fprintf(stderr, "Pas de réponse du serveur.\n"); return 1;
    }
    if (ack.type == MSG_ERROR) {
        fprintf(stderr, "\033[31m[REFUSÉ] %s\033[0m\n", ack.body);
        close(server_fd);
        return 1;
    }

    printf("\033[32m[INFO] Connecté en tant que \033[1m%s\033[0m\n", my_pseudo);
    printf("  Commandes : /msg <pseudo> <texte>  /users  /quit\n\n");

    /* Start receive thread */
    pthread_t rtid;
    pthread_create(&rtid, NULL, recv_thread, NULL);
    pthread_detach(rtid);

    /* Main input loop */
    char line[MAX_BODY];
    while (running) {
        printf("\033[1;32m%s\033[0m> ", my_pseudo);
        fflush(stdout);

        if (!fgets(line, sizeof(line), stdin)) break;
        line[strcspn(line, "\n")] = '\0';

        /* Clear the prompt line (recv thread may have printed above it) */
        if (handle_input(line) < 0) break;
    }

    running = 0;
    close(server_fd);
    printf("[INFO] Déconnecté. Au revoir !\n");
    return 0;
}
