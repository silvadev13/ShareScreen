/* SPDX-License-Identifier: GPL-3.0-only */
/* Procura quem está transmitindo: na rede e, em computadores, no adb. */
#pragma once

#include "link.h"

#define MAX_FOUND 16

struct found {
    char name[64], target[80];
    bool ready;
    int64_t seen; /* 0: veio do adb */
};

struct discover {
    pthread_mutex_t lock;
    struct found list[MAX_FOUND];
    int n;
    bool no_adb;
    atomic_bool stop, paused;
    pthread_t thread;
};

bool discover_start(struct discover *);
void discover_stop(struct discover *);
int discover_copy(struct discover *, struct found out[MAX_FOUND], bool *no_adb);
