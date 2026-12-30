/* SPDX-License-Identifier: GPL-3.0-only */
/* Quem transmite: espera um receptor, confere o código e entrega o canal. */
#pragma once

#include "link.h"

struct serve {
    /* transmite até o canal cair ou stop; não fecha o canal */
    void (*stream)(struct link *, struct serve *);
    void *arg;
    char name[64]; /* como aparece para quem procura */

    atomic_uint code; /* de 0 a 999999 */
    atomic_bool stop, connected;
    atomic_int fd; /* a conexão atual, para serve_stop() */
};

/* Bloqueia até serve_stop(). false: a porta está ocupada. */
bool serve_run(struct serve *);
void serve_stop(struct serve *);
