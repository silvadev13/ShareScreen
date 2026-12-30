/* SPDX-License-Identifier: GPL-3.0-only */
/* Fala direto com o servidor do adb do computador, sem port forward nem processos. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

struct adb_device {
    char serial[64], name[64];
    bool ready; /* false: falta autorizar a depuração na tela do aparelho */
};

/* -1: não há adb neste computador */
int adb_devices(struct adb_device *, int max);
/* Conecta ao app que está transmitindo. Se ele não estiver, abre o app lá e devolve -1. */
int adb_connect_app(const char *serial);
/* Depuração por Wi-Fi. Com pairing_code, pareia; sem, conecta. message: a resposta do adb. */
bool adb_wifi(const char *address, const char *pairing_code, char *message, size_t size);
