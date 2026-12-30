/* SPDX-License-Identifier: GPL-3.0-only */
#include "discover.h"

#include <stdio.h>
#include <string.h>

#include "adb.h"

#define FORGET_US 4000000

static void shout(int udp)
{
    struct iface all[16];
    int n = list_ifaces(all, 16);

    for (int i = 0; i < n; ++i) {
        struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr = all[i].broadcast };

        sendto(udp, ASK, sizeof ASK - 1, 0, (struct sockaddr *)&to, sizeof to);
    }
}

static void add(struct discover *d, const struct found *f)
{
    int i;

    for (i = 0; i < d->n && strcmp(d->list[i].target, f->target) != 0; ++i)
        ;
    if (i == MAX_FOUND)
        return;
    d->list[i] = *f;
    if (i == d->n)
        ++d->n;
}

/* tira quem sumiu; keep_adb: só os da rede envelhecem */
static void forget(struct discover *d, bool keep_adb)
{
    int64_t now = now_us();
    int n = 0;

    for (int i = 0; i < d->n; ++i)
        if (d->list[i].seen ? now - d->list[i].seen < FORGET_US : keep_adb)
            d->list[n++] = d->list[i];
    d->n = n;
}

static void hear(struct discover *d, int udp)
{
    char text[128];
    struct sockaddr_in from;
    socklen_t size = sizeof from;
    struct found f = { .ready = true, .seen = now_us() };
    int n = (int)recvfrom(udp, text, sizeof text - 1, 0, (struct sockaddr *)&from, &size);

    if (n < (int)sizeof ANSWER - 1 || memcmp(text, ANSWER, sizeof ANSWER - 1) != 0)
        return;
    text[n] = '\0';
    snprintf(f.name, sizeof f.name, "%s", text + sizeof ANSWER - 1);
    inet_ntop(AF_INET, &from.sin_addr, f.target, sizeof f.target);
    pthread_mutex_lock(&d->lock);
    add(d, &f);
    pthread_mutex_unlock(&d->lock);
}

static void ask_adb(struct discover *d)
{
#ifndef __ANDROID__
    struct adb_device all[MAX_FOUND];
    int n = adb_devices(all, MAX_FOUND);

    pthread_mutex_lock(&d->lock);
    d->no_adb = n < 0;
    forget(d, false);
    for (int i = 0; i < n; ++i) {
        struct found f = { .ready = all[i].ready };

        snprintf(f.name, sizeof f.name, "%s", all[i].name);
        snprintf(f.target, sizeof f.target, "adb:%s", all[i].serial);
        add(d, &f);
    }
    pthread_mutex_unlock(&d->lock);
#else
    pthread_mutex_lock(&d->lock);
    forget(d, false);
    pthread_mutex_unlock(&d->lock);
#endif
}

static void *run(void *arg)
{
    struct discover *d = arg;
    int yes = 1, udp = (int)socket(AF_INET, SOCK_DGRAM, 0);

    if (udp >= 0)
        setsockopt(udp, SOL_SOCKET, SO_BROADCAST, (const void *)&yes, sizeof yes);
    while (!atomic_load(&d->stop)) {
        int64_t end = now_us() + 1000000;

        if (atomic_load(&d->paused)) {
            sleep_ms(100);
            continue;
        }
        if (udp >= 0)
            shout(udp);
        ask_adb(d);
        while (now_us() < end && !atomic_load(&d->stop)) {
            if (udp < 0)
                sleep_ms(100);
            else if (wait_readable(udp, 100))
                hear(d, udp);
        }
    }
    if (udp >= 0)
        close_socket(udp);
    return NULL;
}

bool discover_start(struct discover *d)
{
    memset(d, 0, sizeof *d);
    pthread_mutex_init(&d->lock, NULL);
    return pthread_create(&d->thread, NULL, run, d) == 0;
}

void discover_stop(struct discover *d)
{
    atomic_store(&d->stop, true);
    pthread_join(d->thread, NULL);
    pthread_mutex_destroy(&d->lock);
}

int discover_copy(struct discover *d, struct found out[MAX_FOUND], bool *no_adb)
{
    int n;

    pthread_mutex_lock(&d->lock);
    n = d->n;
    memcpy(out, d->list, sizeof d->list);
    *no_adb = d->no_adb;
    pthread_mutex_unlock(&d->lock);
    return n;
}
