/* SPDX-License-Identifier: GPL-3.0-only */
/* O canal entre quem transmite e quem recebe: soquetes, criptografia e mensagens. */
#pragma once

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <monocypher.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define close_socket closesocket
#define SHUT_RDWR SD_BOTH
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define close_socket close
#endif

#define PORT 47800 /* TCP: vídeo; UDP: descoberta */
#define LOCAL_NAME "sharescreen" /* soquete abstrato, alcançado pelo adb */
#define ASK "SHARESCREEN?"
#define ANSWER "SHARESCREEN!"

enum result {
    R_END, /* alguém parou por vontade própria */
    R_DIAL,
    R_CODE,
    R_LOST,
    R_DECODER,
    R_NOT_SHARING, /* o adb chegou ao aparelho, mas ele não está transmitindo */
    R_COUNT
};

/* Tipos de mensagem. Cada uma leva um tempo em microssegundos. */
enum {
    M_HELLO = 'H',
    M_CONFIG = 'C', /* largura e altura (2 bytes cada) e SPS/PPS */
    M_FRAME = 'F',
    M_PING = 'P', /* tempo: relógio de quem recebe */
    M_PONG = 'Q' /* o mesmo tempo; dados: relógio de quem transmite */
};

struct buffer {
    uint8_t *data;
    size_t cap;
};

struct link {
    int fd;
    pthread_mutex_t lock; /* de tx e out */
    crypto_aead_ctx tx, rx;
    struct buffer in, out;
};

struct message {
    char type;
    int64_t time;
    const uint8_t *data; /* válido até o próximo link_recv() */
    size_t size;
};

int64_t now_us(void);
void sleep_ms(int ms);
bool random_bytes(void *out, size_t size);

void set_timeouts(int fd, int ms);
bool send_all(int fd, const void *data, size_t size);
bool recv_all(int fd, void *data, size_t size);
bool wait_readable(int fd, int ms);
int dial(const char *ip, int port, int timeout_ms); /* -1 se falhar */

/* Toma posse de fd mesmo quando falha. R_END é sucesso. */
enum result link_open(struct link *, int fd, const char *code, bool server);
void link_close(struct link *);
bool link_send(struct link *, char type, int64_t time, const void *a, size_t an, const void *b, size_t bn);
bool link_recv(struct link *, struct message *);

struct iface {
    struct in_addr ip, broadcast;
};
int list_ifaces(struct iface *, int max);
