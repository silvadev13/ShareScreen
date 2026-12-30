/* SPDX-License-Identifier: GPL-3.0-only */
#include "receive.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "adb.h"

#define PING_US 250000

/* A ida e volta mais curta é a que menos esperou em filas: só ela acerta o relógio. */
static void on_pong(struct receive *r, const struct message *m, int64_t *best)
{
    int64_t now = now_us(), trip = now - m->time, theirs;

    if (m->size != sizeof theirs)
        return;
    memcpy(&theirs, m->data, sizeof theirs); /* todas as plataformas são little-endian */
    *best += *best / 50 + 1; /* os relógios se afastam aos poucos */
    if (trip > *best)
        return;
    *best = trip;
    atomic_store(&r->offset, theirs - (m->time + trip / 2));
    atomic_store(&r->timed, true);
}

static enum result receive_loop(struct receive *r, struct link *l)
{
    int64_t next_ping = 0, last = now_us(), best = 10000000;
    struct message m;

    while (!atomic_load(&r->stop)) {
        int64_t now = now_us();

        if (now >= next_ping) {
            if (!link_send(l, M_PING, now, NULL, 0, NULL, 0))
                return R_LOST;
            next_ping = now + PING_US;
        }
        if (!wait_readable(l->fd, (int)((next_ping - now) / 1000) + 1)) {
            if (now - last > 3000000)
                return R_LOST;
            continue;
        }
        if (!link_recv(l, &m))
            return R_LOST;
        last = now;
        atomic_fetch_add(&r->bytes, m.size);
        if (m.type == M_PONG)
            on_pong(r, &m, &best);
        else if (m.type == M_ENCODE)
            atomic_store(&r->encode, m.time);
        else if (m.type == M_CONFIG && m.size > 4) {
            if (!r->config(r, m.data[0] | m.data[1] << 8, m.data[2] | m.data[3] << 8, m.data + 4, m.size - 4))
                return R_DECODER;
        } else if (m.type == M_FRAME) {
            if (atomic_load(&r->timed)) {
                atomic_fetch_add(&r->arrive, now_us() + atomic_load(&r->offset) - m.time);
                atomic_fetch_add(&r->arrived, 1);
            }
            if (!r->frame(r, m.data, m.size, m.time))
                return R_DECODER;
        }
    }
    return R_END;
}

enum result receive_run(struct receive *r, const char *target, const char *code)
{
    struct link l;
    enum result result;
    int fd;

    atomic_store(&r->fd, -1);
#ifndef __ANDROID__
    if (strncmp(target, "adb:", 4) == 0) {
        fd = adb_connect_app(target + 4);
        code = "";
        if (fd < 0)
            return R_NOT_SHARING;
    } else
#endif
        fd = dial(target, PORT, 4000);
    if (fd < 0)
        return R_DIAL;
    result = link_open(&l, fd, code, false, r->screen);
    if (result != R_END)
        return result;
    atomic_store(&r->fd, l.fd);
    set_timeouts(l.fd, 3000);
    hurry();
    result = receive_loop(r, &l);
    atomic_store(&r->fd, -1);
    link_close(&l);
    return atomic_load(&r->stop) ? R_END : result;
}

void receive_stop(struct receive *r)
{
    int fd;

    atomic_store(&r->stop, true);
    fd = atomic_load(&r->fd);
    if (fd >= 0)
        shutdown(fd, SHUT_RDWR);
}

double receive_latency(struct receive *r, int64_t time)
{
    return (now_us() + atomic_load(&r->offset) - time) / 1000.0;
}

void receive_stats(struct receive *r, char *text, size_t size, int frames, int64_t elapsed, double latency)
{
    int arrived = atomic_exchange(&r->arrived, 0);
    double sum = (double)atomic_exchange(&r->arrive, 0) / 1000, encode = (double)atomic_load(&r->encode) / 1000;
    int n = snprintf(text, size, "%.0f ms · %.0f fps · %.1f Mb/s", latency, frames * 1e6 / (double)elapsed,
                     (double)atomic_exchange(&r->bytes, 0) * 8 / (double)elapsed);

    sum = arrived ? fmax(sum / arrived, encode) : 0; /* o relógio de lá é estimado: a rede não é negativa */
    if (arrived > 0 && encode > 0 && n > 0 && (size_t)n < size)
        snprintf(text + n, size - (size_t)n, " · codificar %.0f + rede %.0f + mostrar %.0f", encode,
                 sum - encode, fmax(latency - sum, 0));
}

const char *result_text(int r)
{
    static const char *const texts[R_COUNT] = {
        [R_DIAL] = "Não achei esse aparelho. Confira o endereço e se os dois estão na mesma rede.",
        [R_CODE] = "Código incorreto. Confira o que aparece no outro aparelho.",
        [R_LOST] = "A transmissão terminou",
        [R_DECODER] = "Este aparelho não conseguiu mostrar o vídeo",
        [R_NOT_SHARING] = "Abra o ShareScreen no celular, toque em Transmitir a tela e tente de novo."
    };

    return r >= 0 && r < R_COUNT ? texts[r] : NULL;
}
