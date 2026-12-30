/* SPDX-License-Identifier: GPL-3.0-only */
/* O que a interface pede a cada sistema. */
#pragma once

#include <vulkui/app.h>

#include "link.h"

/* Abre a imagem em tela cheia (Android) ou em outra janela. */
void platform_play(VulkUIApp *, const char *target, const char *code);
/* Como terminou a última vez, ou -1. Só diz uma vez. */
int platform_play_result(void);
bool platform_is_playing(void);

#ifdef __ANDROID__
struct sharing {
    bool on, connected;
    unsigned code;
    int fps, kbps;
};
void platform_share(VulkUIApp *, int fps, int lines); /* 0: sem limite */
void platform_stop_sharing(VulkUIApp *);
struct sharing platform_sharing(void);
#endif
