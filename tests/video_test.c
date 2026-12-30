/* SPDX-License-Identifier: GPL-3.0-only */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "video.h"

static void fit(int w, int h, int sw, int sh, int lines, int rw, int rh)
{
    video_fit(&w, &h, (const uint16_t[]){ (uint16_t)sw, (uint16_t)sh }, lines);
    assert(w == rw && h == rh);
}

/* Sem argumentos testa; com um arquivo H.264, troca o SPS dele para outro programa conferir. */
int main(int argc, char **argv)
{
    static uint8_t data[1 << 20];
    /* Baseline 640x480, sem VUI, seguido do PPS */
    static const uint8_t plain[] = { 0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1e, 0xda, 0x02, 0x80, 0xf6, 0x40,
                                     0, 0, 0, 1, 0x68, 0xce, 0x3c, 0x80 };
    uint8_t out[SPS_MAX], again[SPS_MAX];
    size_t used, n, m;

    if (argc == 3) {
        FILE *in = fopen(argv[1], "rb"), *to = fopen(argv[2], "wb");
        size_t size = fread(data, 1, sizeof data, in);

        n = video_no_reorder(data, size, out, &used);
        assert(n > 0);
        fwrite(out, 1, n, to);
        fwrite(data + used, 1, size - used, to);
        fclose(in);
        fclose(to);
        return 0;
    }

    fit(1080, 2400, 0, 0, 0, 1080, 2400);
    fit(1080, 2400, 0, 0, 720, 720, 1600);
    fit(1080, 2400, 1920, 1080, 0, 486, 1080); /* de pé numa TV */
    fit(2400, 1080, 1920, 1080, 0, 1920, 864);
    fit(2400, 1080, 1080, 2400, 0, 2400, 1080); /* o outro celular gira */
    fit(720, 1600, 1440, 3200, 1080, 720, 1600); /* nunca aumenta */

    n = video_no_reorder(plain, sizeof plain, out, &used);
    assert(n > 13 && used == 13);
    m = video_no_reorder(out, n, again, &used); /* agora com VUI: nada mais muda */
    assert(m == n && used == n && memcmp(out, again, n) == 0);
    assert(video_no_reorder(plain + 13, 8, out, &used) == 0 && used == 0); /* não é SPS */
    for (size_t i = 0; i < 12; ++i) /* cortado: nunca lê além do fim */
        assert(video_no_reorder(plain, i, out, &used) == 0);
    puts("ok");
    return 0;
}
