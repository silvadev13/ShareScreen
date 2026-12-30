/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE /* struct ucred */
#include "serve.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/un.h>

#define MAX_WRONG 5 /* tentativas até o código mudar */

static void new_code(struct serve *s)
{
    uint32_t r = 0;

    if (!random_bytes(&r, sizeof r))
        atomic_store(&s->stop, true);
    atomic_store(&s->code, r % 1000000);
}

static int listen_on(int family, int type, const void *address, socklen_t size)
{
    int one = 1, fd = socket(family, type | SOCK_CLOEXEC, 0);

    if (fd < 0)
        return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, address, size) != 0 || (type == SOCK_STREAM && listen(fd, 2) != 0)) {
        close(fd);
        return -1;
    }
    return fd;
}

/* O soquete local não pede código, então só vale para o adb: shell ou root. */
static bool is_adb(int fd)
{
    struct ucred who;
    socklen_t size = sizeof who;

    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &size) == 0 && (who.uid == 0 || who.uid == 2000);
}

static void answer(struct serve *s, int udp)
{
    char text[sizeof ANSWER + sizeof s->name];
    struct sockaddr_in from;
    socklen_t size = sizeof from;
    ssize_t n = recvfrom(udp, text, sizeof text, MSG_DONTWAIT, (struct sockaddr *)&from, &size);

    if (n != sizeof ASK - 1 || memcmp(text, ASK, sizeof ASK - 1) != 0)
        return;
    n = snprintf(text, sizeof text, ANSWER "%s", s->name);
    sendto(udp, text, (size_t)n, MSG_DONTWAIT, (struct sockaddr *)&from, size);
}

static enum result attend(struct serve *s, int fd, bool local)
{
    struct link l;
    char code[8] = "";
    enum result r;
    int low = 16 * 1024;

    if (!local)
        snprintf(code, sizeof code, "%06u", atomic_load(&s->code));
    atomic_store(&s->fd, fd);
    if (atomic_load(&s->stop)) /* serve_stop() pode ter passado antes de ver fd */
        shutdown(fd, SHUT_RDWR);
    r = link_open(&l, fd, code, true, NULL);
    if (r == R_END) {
        /* O atraso mora nas filas: quando a rede não dá conta, é melhor o codificador
         * esperar do que acumular quadros velhos no sistema. */
        if (local)
            setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &(int){ 64 * 1024 }, sizeof(int));
        else
            setsockopt(fd, IPPROTO_TCP, TCP_NOTSENT_LOWAT, &low, sizeof low);
        set_timeouts(fd, 3000);
        atomic_store(&s->connected, true);
        s->stream(&l, s);
        atomic_store(&s->connected, false);
        atomic_store(&s->fd, -1);
        link_close(&l);
    } else {
        atomic_store(&s->fd, -1);
    }
    return r;
}

bool serve_run(struct serve *s)
{
    struct sockaddr_in any = { .sin_family = AF_INET, .sin_port = htons(PORT) };
    struct sockaddr_un local = { .sun_family = AF_UNIX, .sun_path = "\0" LOCAL_NAME };
    struct pollfd p[3];
    int wrong = 0;

    new_code(s);
    p[0].fd = listen_on(AF_INET, SOCK_STREAM, &any, sizeof any);
    p[1].fd = listen_on(AF_UNIX, SOCK_STREAM, &local, offsetof(struct sockaddr_un, sun_path) + sizeof LOCAL_NAME);
    p[2].fd = listen_on(AF_INET, SOCK_DGRAM, &any, sizeof any);
    p[0].events = p[1].events = p[2].events = POLLIN;

    while (p[0].fd >= 0 && !atomic_load(&s->stop)) {
        if (poll(p, 3, 200) <= 0)
            continue;
        if (p[2].revents)
            answer(s, p[2].fd);
        for (int i = 0; i < 2 && !atomic_load(&s->stop); ++i) {
            int fd = p[i].revents & POLLIN ? accept4(p[i].fd, NULL, NULL, SOCK_CLOEXEC) : -1;

            if (fd < 0)
                continue;
            if (i == 1 && !is_adb(fd)) {
                close(fd);
                continue;
            }
            if (attend(s, fd, i == 1) != R_CODE)
                continue;
            sleep_ms(500);
            if (++wrong % MAX_WRONG == 0)
                new_code(s);
        }
    }
    for (int i = 0; i < 3; ++i)
        if (p[i].fd >= 0)
            close(p[i].fd);
    return p[0].fd >= 0;
}

void serve_stop(struct serve *s)
{
    int fd;

    atomic_store(&s->stop, true);
    fd = atomic_load(&s->fd);
    if (fd >= 0)
        shutdown(fd, SHUT_RDWR);
}
