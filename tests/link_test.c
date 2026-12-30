/* SPDX-License-Identifier: GPL-3.0-only */
/* Transmite para si mesmo: código certo, código errado e quadros inteiros e em ordem. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "receive.h"
#include "serve.h"

#define FRAMES 50

static struct serve serve = { .name = "teste" };
static uint8_t big[300000];
static int frames, configs;

static void stream(struct link *l, struct serve *s)
{
    static const uint8_t config[] = { 0x38, 0x04, 0x60, 0x09, 1, 2, 3 }; /* 1080 x 2400 */
    struct message m;

    (void)s;
    assert(l->screen[0] == 1920 && l->screen[1] == 1080);
    assert(link_send(l, M_CONFIG, 0, config, 4, config + 4, 3));
    for (int i = 0; i < FRAMES; ++i) {
        memset(big, i, sizeof big);
        assert(link_send(l, M_FRAME, i, big, sizeof big - (size_t)i, NULL, 0));
    }
    assert(link_recv(l, &m) && m.type == M_PING);
    while (link_recv(l, &m)) /* até o receptor desligar */
        ;
}

static bool on_config(struct receive *r, int w, int h, const uint8_t *data, size_t size)
{
    (void)r;
    assert(w == 1080 && h == 2400 && size == 3 && data[2] == 3);
    ++configs;
    return true;
}

static bool on_frame(struct receive *r, const uint8_t *data, size_t size, int64_t time)
{
    assert(time == frames && size == sizeof big - (size_t)time && data[0] == time && data[size - 1] == time);
    if (++frames == FRAMES)
        receive_stop(r);
    return true;
}

static void *serve_thread(void *arg)
{
    assert(serve_run(arg));
    return NULL;
}

int main(void)
{
    struct receive r = { .screen = { 1920, 1080 }, .config = on_config, .frame = on_frame };
    char right[8], wrong[8];
    pthread_t thread;

    serve.stream = stream;
    pthread_create(&thread, NULL, serve_thread, &serve);
    sleep_ms(300);
    snprintf(right, sizeof right, "%06u", atomic_load(&serve.code));
    snprintf(wrong, sizeof wrong, "%06u", (atomic_load(&serve.code) + 1) % 1000000);

    assert(receive_run(&r, "127.0.0.1", wrong) == R_CODE);
    assert(receive_run(&r, "127.0.0.1", "") == R_CODE);
    assert(frames == 0 && configs == 0);
    assert(receive_run(&r, "127.0.0.1", right) == R_END);
    assert(frames == FRAMES && configs == 1);
    assert(receive_run(&(struct receive){ 0 }, "não é um IP", right) == R_DIAL);

    /* depois de 5 erros o código muda */
    for (int i = 0; i < 3; ++i)
        assert(receive_run(&(struct receive){ 0 }, "127.0.0.1", wrong) == R_CODE);
    sleep_ms(800);
    assert(receive_run(&(struct receive){ 0 }, "127.0.0.1", right) == R_CODE);

    serve_stop(&serve);
    pthread_join(thread, NULL);
    puts("ok");
    return 0;
}
