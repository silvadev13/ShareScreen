/* SPDX-License-Identifier: GPL-3.0-only */
/* O que se faz com o vídeo antes de ele sair: tamanho e cabeçalho H.264. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Encolhe w x h para caber em screen (0 x 0: sem limite; mais alta que larga: ela gira) e para o
 * lado menor não passar de lines (0: sem limite). */
void video_fit(int *w, int *h, const uint16_t screen[2], int lines);

#define SPS_MAX 256
/* Se data começa com um SPS, escreve em out o mesmo SPS dizendo que os quadros já vêm na ordem.
 * Sem isso muitos decodificadores seguram quadros à espera de um que venha antes. Devolve o
 * tamanho em out, e em used quantos bytes de data ele substitui; 0 se não há o que trocar. */
size_t video_no_reorder(const uint8_t *data, size_t size, uint8_t out[SPS_MAX], size_t *used);
