/* SPDX-License-Identifier: GPL-3.0-only */
#include "adb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "link.h"

static bool start_server(void)
{
#ifdef _WIN32
    STARTUPINFOA start = { .cb = sizeof start };
    PROCESS_INFORMATION process;
    char command[] = "adb start-server";

    /* procura na pasta do programa e depois no PATH */
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &start, &process))
        return false;
    WaitForSingleObject(process.hProcess, 10000);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    return true;
#else
    return system("adb start-server >/dev/null 2>&1") == 0;
#endif
}

/* pedido: 4 dígitos hexadecimais com o tamanho e o texto; resposta: OKAY ou FAIL */
static bool ask(int fd, const char *service)
{
    char text[512], status[4];
    int n = snprintf(text, sizeof text, "%04x%s", (unsigned)strlen(service), service);

    return n > 0 && n < (int)sizeof text && send_all(fd, text, (size_t)n) && recv_all(fd, status, 4) &&
           memcmp(status, "OKAY", 4) == 0;
}

static int open_server(void)
{
    static atomic_llong last_try;
    int64_t now = now_us(), last;
    int fd = dial("127.0.0.1", 5037, 1000);

    if (fd < 0) {
        last = atomic_load(&last_try);
        if (last && now - last < 10000000)
            return -1;
        atomic_store(&last_try, now);
        if (start_server())
            fd = dial("127.0.0.1", 5037, 1000);
    }
    if (fd >= 0)
        set_timeouts(fd, 15000); /* parear espera pelo aparelho */
    return fd;
}

static bool read_text(int fd, char *text, size_t size)
{
    char digits[5] = "";
    size_t n;

    if (!recv_all(fd, digits, 4))
        return false;
    n = strtoul(digits, NULL, 16);
    if (n >= size)
        n = size - 1;
    if (!recv_all(fd, text, n))
        return false;
    text[n] = '\0';
    return true;
}

int adb_devices(struct adb_device *out, int max)
{
    char text[4096], *line, *next;
    int n = 0, fd = open_server();

    if (fd < 0)
        return -1;
    if (!ask(fd, "host:devices-l") || !read_text(fd, text, sizeof text))
        text[0] = '\0';
    close_socket(fd);
    for (line = text; *line && n < max; line = next) {
        struct adb_device *d = &out[n];
        char state[32], *model;

        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        else
            next = line + strlen(line);
        if (sscanf(line, "%63s %31s", d->serial, state) != 2 || strcmp(state, "offline") == 0)
            continue;
        d->ready = strcmp(state, "device") == 0;
        model = strstr(line, "model:");
        snprintf(d->name, sizeof d->name, "%.*s", model ? (int)strcspn(model + 6, " ") : 63,
                 model ? model + 6 : d->serial);
        for (char *c = d->name; model && *c; ++c)
            if (*c == '_')
                *c = ' ';
        ++n;
    }
    return n;
}

static int open_on_device(const char *serial, const char *service)
{
    char transport[128];
    int fd = open_server();

    if (fd < 0)
        return -1;
    snprintf(transport, sizeof transport, "host:transport:%s", serial);
    if (ask(fd, transport) && ask(fd, service))
        return fd;
    close_socket(fd);
    return -1;
}

int adb_connect_app(const char *serial)
{
    int fd = open_on_device(serial, "localabstract:" LOCAL_NAME);
    char ignored;

    if (fd >= 0)
        return fd;
    fd = open_on_device(serial, "shell:am start -n dev.silvadev13.sharescreen/.MainActivity");
    if (fd >= 0) {
        while (recv(fd, &ignored, 1, 0) > 0) /* até o comando terminar */
            ;
        close_socket(fd);
    }
    return -1;
}

bool adb_wifi(const char *address, const char *pairing_code, char *message, size_t size)
{
    char service[256];
    int fd = open_server();
    bool ok;

    snprintf(message, size, "O adb não respondeu");
    if (fd < 0)
        return false;
    if (pairing_code[0])
        snprintf(service, sizeof service, "host:pair:%s:%s", pairing_code, address);
    else
        snprintf(service, sizeof service, "host:connect:%s", address);
    ok = ask(fd, service);
    ok = read_text(fd, message, size) && ok;
    close_socket(fd);
    /* o adb responde OKAY até quando falha */
    return ok && (strncmp(message, "connected", 9) == 0 || strncmp(message, "already", 7) == 0 ||
                  strncmp(message, "Successfully", 12) == 0);
}
