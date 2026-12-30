/* SPDX-License-Identifier: GPL-3.0-only */
/* Quem recebe: conecta, mede o atraso e entrega cada quadro ao decodificador. */
#pragma once

#include "link.h"

struct receive {
    /* false: não dá para decodificar */
    bool (*config)(struct receive *, int width, int height, const uint8_t *data, size_t size);
    bool (*frame)(struct receive *, const uint8_t *data, size_t size, int64_t time);

    atomic_bool stop;
    atomic_int fd;
    atomic_llong offset; /* relógio de quem transmite menos o daqui, em µs */
    atomic_bool timed; /* offset já vale */
    atomic_ullong bytes;
};

/* target: um IP, ou "adb:SERIAL". Bloqueia até acabar. */
enum result receive_run(struct receive *, const char *target, const char *code);
void receive_stop(struct receive *);
/* ms entre o quadro sair da tela de lá e agora */
double receive_latency(struct receive *, int64_t time);
