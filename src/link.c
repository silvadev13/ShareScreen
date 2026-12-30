/* SPDX-License-Identifier: GPL-3.0-only */
#include "link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <ntsecapi.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/resource.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_MESSAGE (16u << 20)
#define HEADER 20 /* tamanho e MAC */
#define PREFIX 9 /* tipo e tempo */
#define ARGON_BLOCKS 16384 /* de 1 KiB */

int64_t now_us(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * INT64_C(1000000) + t.tv_nsec / 1000;
}

void sleep_ms(int ms)
{
    nanosleep(&(struct timespec){ ms / 1000, ms % 1000 * 1000000L }, NULL);
}

void hurry(void)
{
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#else
    setpriority(PRIO_PROCESS, 0, -10); /* no Linux vale só para a thread; fora do Android costuma ser negado */
#endif
}

bool random_bytes(void *out, size_t size)
{
#ifdef _WIN32
    return RtlGenRandom(out, (ULONG)size);
#else
    FILE *f = fopen("/dev/urandom", "rb");
    bool ok = f && fread(out, 1, size, f) == size;

    if (f)
        fclose(f);
    return ok;
#endif
}

/* ---- soquetes ---- */

void set_timeouts(int fd, int ms)
{
#ifdef _WIN32
    DWORD t = (DWORD)ms;
#else
    struct timeval t = { ms / 1000, ms % 1000 * 1000 };
#endif
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const void *)&t, sizeof t);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const void *)&t, sizeof t);
}

bool send_all(int fd, const void *data, size_t size)
{
    const char *p = data;

    while (size > 0) {
        int n = (int)send(fd, p, (int)size, MSG_NOSIGNAL);

        if (n <= 0)
            return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

bool recv_all(int fd, void *data, size_t size)
{
    char *p = data;

    while (size > 0) {
        int n = (int)recv(fd, p, (int)size, 0);

        if (n <= 0)
            return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

bool wait_readable(int fd, int ms)
{
    fd_set set;
    struct timeval t = { ms / 1000, ms % 1000 * 1000 };

    FD_ZERO(&set);
    FD_SET(fd, &set);
    return select(fd + 1, &set, NULL, NULL, &t) > 0;
}

static void set_blocking(int fd, bool on)
{
#ifdef _WIN32
    u_long nonblocking = !on;

    ioctlsocket(fd, FIONBIO, &nonblocking);
#else
    int flags = fcntl(fd, F_GETFL);

    fcntl(fd, F_SETFL, on ? flags & ~O_NONBLOCK : flags | O_NONBLOCK);
#endif
}

int dial(const char *ip, int port, int timeout_ms)
{
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    struct timeval t = { timeout_ms / 1000, timeout_ms % 1000 * 1000 };
    fd_set writable, failed;
    int fd, error = 0, room = 64 * 1024;
    socklen_t size = sizeof error;

    if (inet_pton(AF_INET, ip, &to.sin_addr) != 1)
        return -1;
    fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    /* quem não dá conta de mostrar tem de frear quem envia, e não guardar segundos de vídeo */
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const void *)&room, sizeof room);
    set_blocking(fd, false);
    FD_ZERO(&writable);
    FD_ZERO(&failed); /* o Windows avisa por aqui */
    FD_SET(fd, &writable);
    FD_SET(fd, &failed);
    if (connect(fd, (struct sockaddr *)&to, sizeof to) != 0 &&
        (select(fd + 1, NULL, &writable, &failed, &t) <= 0 || !FD_ISSET(fd, &writable) ||
         getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&error, &size) != 0 || error != 0)) {
        close_socket(fd);
        return -1;
    }
    set_blocking(fd, true);
    return fd;
}

int list_ifaces(struct iface *out, int max)
{
    int n = 0;
#ifdef _WIN32
    INTERFACE_INFO all[32];
    DWORD size = 0, i;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);

    if (s == INVALID_SOCKET)
        return 0;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, NULL, 0, all, sizeof all, &size, NULL, NULL) != 0)
        size = 0;
    closesocket(s);
    for (i = 0; i < size / sizeof *all && n < max; ++i) {
        u_long flags = all[i].iiFlags;

        if (!(flags & IFF_UP) || !(flags & IFF_BROADCAST) || (flags & IFF_LOOPBACK))
            continue;
        out[n].ip = all[i].iiAddress.AddressIn.sin_addr;
        out[n].broadcast.s_addr = out[n].ip.s_addr | ~all[i].iiNetmask.AddressIn.sin_addr.s_addr;
        ++n;
    }
#else
    struct ifaddrs *all, *a;

    if (getifaddrs(&all) != 0)
        return 0;
    for (a = all; a && n < max; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !a->ifa_netmask ||
            !(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_BROADCAST) || (a->ifa_flags & IFF_LOOPBACK))
            continue;
        out[n].ip = ((struct sockaddr_in *)a->ifa_addr)->sin_addr;
        out[n].broadcast.s_addr = out[n].ip.s_addr | ~((struct sockaddr_in *)a->ifa_netmask)->sin_addr.s_addr;
        ++n;
    }
    freeifaddrs(all);
#endif
    return n;
}

/* ---- mensagens cifradas ---- */

static bool reserve(struct buffer *b, size_t size)
{
    uint8_t *p;

    if (size <= b->cap)
        return true;
    size += size / 2;
    p = realloc(b->data, size);
    if (!p)
        return false;
    b->data = p;
    b->cap = size;
    return true;
}

static void put(uint8_t *out, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out[i] = (uint8_t)(v >> 8 * i);
}

static uint64_t get(const uint8_t *in, int bytes)
{
    uint64_t v = 0;

    for (int i = 0; i < bytes; ++i)
        v |= (uint64_t)in[i] << 8 * i;
    return v;
}

bool link_send(struct link *l, char type, int64_t time, const void *a, size_t an, const void *b, size_t bn)
{
    size_t size = PREFIX + an + bn;
    uint8_t *p;
    bool ok = false;

    pthread_mutex_lock(&l->lock);
    if (size <= MAX_MESSAGE && reserve(&l->out, HEADER + size)) {
        p = l->out.data + HEADER;
        p[0] = (uint8_t)type;
        put(p + 1, (uint64_t)time, 8);
        if (an)
            memcpy(p + PREFIX, a, an);
        if (bn)
            memcpy(p + PREFIX + an, b, bn);
        put(l->out.data, size, 4);
        crypto_aead_write(&l->tx, p, l->out.data + 4, NULL, 0, p, size);
        ok = send_all(l->fd, l->out.data, HEADER + size);
    }
    pthread_mutex_unlock(&l->lock);
    return ok;
}

bool link_recv(struct link *l, struct message *m)
{
    uint8_t header[HEADER];
    size_t size;

    if (!recv_all(l->fd, header, sizeof header))
        return false;
    size = (size_t)get(header, 4);
    if (size < PREFIX || size > MAX_MESSAGE || !reserve(&l->in, size) || !recv_all(l->fd, l->in.data, size) ||
        crypto_aead_read(&l->rx, l->in.data, header + 4, NULL, 0, l->in.data, size) != 0)
        return false;
    m->type = (char)l->in.data[0];
    m->time = (int64_t)get(l->in.data + 1, 8);
    m->data = l->in.data + PREFIX;
    m->size = size - PREFIX;
    return true;
}

/* ---- aperto de mão ----
 *
 * X25519 com chaves descartáveis, autenticado pelo código que aparece na tela. Quem só
 * escuta não descobre nada. Quem se põe no meio teria de achar o código, novo a cada
 * transmissão, passando pelo Argon2 dentro do tempo limite da conexão. */

static bool derive(struct link *l, const uint8_t secret[32], const uint8_t client[32], const uint8_t server[32],
                   const uint8_t peer[32], const char *code, bool is_server)
{
    static const uint8_t nonce[24]; /* as chaves nunca se repetem */
    uint8_t seed[96], salt[16], key[32], keys[64];
    void *work = malloc((size_t)ARGON_BLOCKS * 1024);

    if (!work)
        return false;
    memcpy(seed, client, 32);
    memcpy(seed + 32, server, 32);
    crypto_x25519(seed + 64, secret, peer);
    crypto_blake2b(salt, sizeof salt, seed, 64);
    crypto_argon2(key, sizeof key, work,
                  (crypto_argon2_config){ CRYPTO_ARGON2_I, ARGON_BLOCKS, 3, 1 },
                  (crypto_argon2_inputs){ (const uint8_t *)code, salt, (uint32_t)strlen(code), sizeof salt },
                  crypto_argon2_no_extras);
    free(work);
    crypto_blake2b_keyed(keys, sizeof keys, key, sizeof key, seed, sizeof seed);
    crypto_aead_init_x(is_server ? &l->rx : &l->tx, keys, nonce);
    crypto_aead_init_x(is_server ? &l->tx : &l->rx, keys + 32, nonce);
    crypto_wipe(seed, sizeof seed);
    crypto_wipe(key, sizeof key);
    crypto_wipe(keys, sizeof keys);
    return true;
}

static enum result handshake(struct link *l, const char *code, bool server)
{
    uint8_t secret[32], mine[32], peer[32], screen[4];
    struct message m;
    bool ok;

    if (!random_bytes(secret, sizeof secret))
        return R_LOST;
    crypto_x25519_public_key(mine, secret);
    ok = send_all(l->fd, mine, sizeof mine) && recv_all(l->fd, peer, sizeof peer) &&
         derive(l, secret, server ? peer : mine, server ? mine : peer, peer, code, server);
    crypto_wipe(secret, sizeof secret);
    if (!ok)
        return R_LOST;
    /* quem recebe prova primeiro que sabe o código */
    put(screen, l->screen[0], 2);
    put(screen + 2, l->screen[1], 2);
    if (!server && !link_send(l, M_HELLO, 0, screen, sizeof screen, NULL, 0))
        return R_LOST;
    if (!link_recv(l, &m) || m.type != M_HELLO)
        return R_CODE;
    if (server && m.size == sizeof screen) { /* a versão 1.0 não diz */
        l->screen[0] = (uint16_t)get(m.data, 2);
        l->screen[1] = (uint16_t)get(m.data + 2, 2);
    }
    return server && !link_send(l, M_HELLO, 0, NULL, 0, NULL, 0) ? R_LOST : R_END;
}

enum result link_open(struct link *l, int fd, const char *code, bool server, const uint16_t screen[2])
{
    int one = 1, urgent = 0xB8; /* no Wi-Fi, a fila de vídeo em vez da comum */
    enum result r;

    memset(l, 0, sizeof *l);
    l->fd = fd;
    if (screen)
        memcpy(l->screen, screen, sizeof l->screen);
    pthread_mutex_init(&l->lock, NULL);
    /* num soquete local, isto só falha */
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const void *)&one, sizeof one);
    setsockopt(fd, IPPROTO_IP, IP_TOS, (const void *)&urgent, sizeof urgent);
    set_timeouts(fd, 5000);
    r = handshake(l, code, server);
    if (r != R_END)
        link_close(l);
    return r;
}

void link_close(struct link *l)
{
    close_socket(l->fd);
    free(l->in.data);
    free(l->out.data);
    crypto_wipe(&l->tx, sizeof l->tx);
    crypto_wipe(&l->rx, sizeof l->rx);
    pthread_mutex_destroy(&l->lock);
}
