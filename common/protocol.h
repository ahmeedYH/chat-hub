#ifndef PROTOCOL_H
#define PROTOCOL_H

/* =========================================================
 *  Chat Hub – Protocol Definition
 *  All messages follow a fixed-size header + variable body.
 * ========================================================= */

#include <stdint.h>

#define MAX_PSEUDO      32
#define MAX_BODY        512
#define MAX_CLIENTS     64
#define SERVER_VERSION  1

/* ---- Message types ---- */
typedef enum {
    MSG_CONNECT     = 1,   /* Client → Server : pseudo registration      */
    MSG_CONNECT_ACK = 2,   /* Server → Client : OK or REJECT             */
    MSG_PUBLIC      = 3,   /* Client → Server → all clients              */
    MSG_PRIVATE     = 4,   /* Client → Server → one client               */
    MSG_SYSTEM      = 5,   /* Server → Client(s) : join/leave/info       */
    MSG_USERS       = 6,   /* Client → Server : /users request           */
    MSG_USERS_LIST  = 7,   /* Server → Client : user list payload        */
    MSG_DISCONNECT  = 8,   /* Client → Server : clean /quit              */
    MSG_PING        = 9,   /* Server → Client : heartbeat ping           */
    MSG_PONG        = 10,  /* Client → Server : heartbeat pong           */
    MSG_ERROR       = 11   /* Server → Client : error message            */
} MsgType;

/* ---- Wire format ----
 *  [type:1][sender:32][receiver:32][body_len:2][body:body_len]
 *  Total header = 67 bytes; body up to MAX_BODY bytes.
 */
#define HEADER_SIZE  (1 + MAX_PSEUDO + MAX_PSEUDO + 2)

typedef struct {
    uint8_t  type;                  /* MsgType                          */
    char     sender[MAX_PSEUDO];    /* NUL-terminated pseudo            */
    char     receiver[MAX_PSEUDO];  /* NUL-terminated (empty = all)     */
    uint16_t body_len;              /* Length of body in bytes          */
    char     body[MAX_BODY];        /* Message text / payload           */
} Message;

/* Total maximum frame size */
#define MSG_FRAME_SIZE  (HEADER_SIZE + MAX_BODY)

/* ---- Helper: serialize / deserialize to raw bytes ---- */
#include <string.h>
#include <arpa/inet.h>

static inline int msg_serialize(const Message *m, char *buf, int bufsize)
{
    if (bufsize < HEADER_SIZE + m->body_len) return -1;
    int off = 0;
    buf[off++] = (char)m->type;
    memcpy(buf + off, m->sender,   MAX_PSEUDO); off += MAX_PSEUDO;
    memcpy(buf + off, m->receiver, MAX_PSEUDO); off += MAX_PSEUDO;
    uint16_t blen = htons(m->body_len);
    memcpy(buf + off, &blen, 2); off += 2;
    memcpy(buf + off, m->body, m->body_len);
    return HEADER_SIZE + m->body_len;
}

static inline int msg_deserialize(const char *buf, int bufsize, Message *m)
{
    if (bufsize < HEADER_SIZE) return -1;
    int off = 0;
    m->type = (MsgType)(uint8_t)buf[off++];
    memcpy(m->sender,   buf + off, MAX_PSEUDO); off += MAX_PSEUDO;
    memcpy(m->receiver, buf + off, MAX_PSEUDO); off += MAX_PSEUDO;
    uint16_t blen;
    memcpy(&blen, buf + off, 2); off += 2;
    m->body_len = ntohs(blen);
    if (m->body_len > MAX_BODY) return -1;
    if (bufsize < HEADER_SIZE + m->body_len) return -1;
    memcpy(m->body, buf + off, m->body_len);
    m->body[m->body_len] = '\0';
    return HEADER_SIZE + m->body_len;
}

/* ---- Utility: send a full message over a TCP socket ---- */
#include <unistd.h>
static inline int msg_send(int fd, const Message *m)
{
    char buf[MSG_FRAME_SIZE];
    int len = msg_serialize(m, buf, sizeof(buf));
    if (len < 0) return -1;
    int sent = 0;
    while (sent < len) {
        int r = write(fd, buf + sent, len - sent);
        if (r <= 0) return -1;
        sent += r;
    }
    return 0;
}

/* ---- Utility: receive a full message from a TCP socket ---- */
static inline int msg_recv(int fd, Message *m)
{
    char hdr[HEADER_SIZE];
    int got = 0;
    while (got < HEADER_SIZE) {
        int r = read(fd, hdr + got, HEADER_SIZE - got);
        if (r <= 0) return -1;
        got += r;
    }
    /* peek body length */
    uint16_t blen;
    memcpy(&blen, hdr + 1 + MAX_PSEUDO + MAX_PSEUDO, 2);
    blen = ntohs(blen);
    if (blen > MAX_BODY) return -1;

    char body[MAX_BODY + 1];
    got = 0;
    while (got < (int)blen) {
        int r = read(fd, body + got, blen - got);
        if (r <= 0) return -1;
        got += r;
    }
    char frame[MSG_FRAME_SIZE];
    memcpy(frame, hdr, HEADER_SIZE);
    memcpy(frame + HEADER_SIZE, body, blen);
    return msg_deserialize(frame, HEADER_SIZE + blen, m);
}

#endif /* PROTOCOL_H */
