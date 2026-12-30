/* SPDX-License-Identifier: GPL-3.0-only */
#include "video.h"

#include <string.h>

void video_fit(int *w, int *h, const uint16_t screen[2], int lines)
{
    int sw = screen[0], sh = screen[1], less = *w < *h ? *w : *h;
    double k = 1;

    if (sw < sh && *w > *h) {
        sw = screen[1];
        sh = screen[0];
    }
    if (sw && sh) {
        k = (double)sw / *w < k ? (double)sw / *w : k;
        k = (double)sh / *h < k ? (double)sh / *h : k;
    }
    if (lines && (double)lines / less < k)
        k = (double)lines / less;
    *w = (int)(*w * k + 0.5);
    *h = (int)(*h * k + 0.5);
}

/* ---- SPS (H.264, 7.3.2.1.1 e E.1.1) ---- */

struct bits {
    const uint8_t *in;
    size_t at, end; /* em bits */
    uint8_t out[SPS_MAX];
    size_t n;
    bool bad;
};

static void put(struct bits *b, unsigned bit)
{
    if (b->n / 8 >= sizeof b->out) {
        b->bad = true;
        return;
    }
    b->out[b->n / 8] |= (uint8_t)(bit << (7 - b->n % 8));
    ++b->n;
}

static unsigned take(struct bits *b)
{
    unsigned bit;

    if (b->at >= b->end) {
        b->bad = true;
        return 0;
    }
    bit = b->in[b->at / 8] >> (7 - b->at % 8) & 1;
    ++b->at;
    return bit;
}

/* lê e repete na saída */
static uint32_t copy(struct bits *b, int n)
{
    uint32_t v = 0;

    while (n-- > 0) {
        unsigned bit = take(b);

        put(b, bit);
        v = v << 1 | bit;
    }
    return v;
}

static uint32_t copy_ue(struct bits *b)
{
    int zeros = 0;

    while (!b->bad && copy(b, 1) == 0)
        if (++zeros > 31)
            b->bad = true;
    return b->bad ? 0 : (1u << zeros) - 1 + copy(b, zeros);
}

static int32_t copy_se(struct bits *b)
{
    uint32_t v = copy_ue(b);

    return v & 1 ? (int32_t)(v / 2 + 1) : -(int32_t)(v / 2);
}

static void put_ue(struct bits *b, uint32_t v)
{
    int size = 0;

    while ((v + 1) >> (size + 1))
        ++size;
    for (int i = 0; i < size; ++i)
        put(b, 0);
    for (int i = size; i >= 0; --i)
        put(b, (v + 1) >> i & 1);
}

static void copy_scaling(struct bits *b, int size)
{
    int last = 8, next = 8;

    for (int i = 0; i < size && !b->bad; ++i) {
        if (next)
            next = (last + copy_se(b) + 256) % 256;
        last = next ? next : last;
    }
}

static void copy_hrd(struct bits *b)
{
    uint32_t n = copy_ue(b);

    copy(b, 8);
    for (uint32_t i = 0; i <= n && !b->bad; ++i) {
        copy_ue(b);
        copy_ue(b);
        copy(b, 1);
    }
    copy(b, 20);
}

static void copy_vui(struct bits *b)
{
    bool nal, vcl;

    if (copy(b, 1) && copy(b, 8) == 255)
        copy(b, 32);
    if (copy(b, 1))
        copy(b, 1);
    if (copy(b, 1)) {
        copy(b, 4);
        if (copy(b, 1))
            copy(b, 24);
    }
    if (copy(b, 1)) {
        copy_ue(b);
        copy_ue(b);
    }
    if (copy(b, 1)) {
        copy(b, 32);
        copy(b, 32);
        copy(b, 1);
    }
    if ((nal = copy(b, 1)))
        copy_hrd(b);
    if ((vcl = copy(b, 1)))
        copy_hrd(b);
    if (nal || vcl)
        copy(b, 1);
    copy(b, 1);
}

static void rewrite(struct bits *b)
{
    uint32_t profile = copy(b, 8), chroma = 1, refs, type;

    copy(b, 16);
    copy_ue(b);
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44) {
        chroma = copy_ue(b);
        if (chroma == 3)
            copy(b, 1);
        copy_ue(b);
        copy_ue(b);
        copy(b, 1);
        if (copy(b, 1))
            for (int i = 0; i < (chroma == 3 ? 12 : 8); ++i)
                if (copy(b, 1))
                    copy_scaling(b, i < 6 ? 16 : 64);
    }
    copy_ue(b);
    type = copy_ue(b);
    if (type == 0) {
        copy_ue(b);
    } else if (type == 1) {
        copy(b, 1);
        copy_se(b);
        copy_se(b);
        for (uint32_t i = copy_ue(b); i > 0 && !b->bad; --i)
            copy_se(b);
    }
    refs = copy_ue(b);
    copy(b, 1);
    copy_ue(b);
    copy_ue(b);
    if (!copy(b, 1))
        copy(b, 1);
    copy(b, 1);
    if (copy(b, 1))
        for (int i = 0; i < 4; ++i)
            copy_ue(b);

    if (take(b)) {
        put(b, 1);
        copy_vui(b);
        take(b); /* o que havia daqui em diante dá lugar ao nosso */
    } else {
        put(b, 1);
        for (int i = 0; i < 8; ++i)
            put(b, 0);
    }
    put(b, 1); /* bitstream_restriction_flag, e os valores que valem quando ela falta */
    put(b, 1);
    put_ue(b, 2);
    put_ue(b, 1);
    put_ue(b, 16);
    put_ue(b, 16);
    put_ue(b, 0); /* max_num_reorder_frames */
    put_ue(b, refs); /* max_dec_frame_buffering */
    put(b, 1);
}

size_t video_no_reorder(const uint8_t *data, size_t size, uint8_t out[SPS_MAX], size_t *used)
{
    uint8_t raw[SPS_MAX];
    struct bits b = { .in = raw };
    size_t start = 3, end, n = 0;
    int zeros = 0;

    *used = 0;
    if (size > 4 && data[2] == 0)
        ++start;
    if (size < start + 4 || data[0] || data[1] || data[start - 1] != 1 || (data[start] & 31) != 7)
        return 0;
    for (end = start; end < size; ++end)
        if (end + 2 < size && !data[end] && !data[end + 1] && data[end + 2] <= 1)
            break;
    /* sem os bytes que evitam um falso começo de NAL */
    for (size_t i = start + 1; i < end; ++i) {
        if (zeros >= 2 && data[i] == 3) {
            zeros = 0;
            continue;
        }
        if (n == sizeof raw)
            return 0;
        zeros = data[i] ? 0 : zeros + 1;
        raw[n++] = data[i];
    }
    b.end = n * 8;
    rewrite(&b);
    if (b.bad)
        return 0;

    memcpy(out, data, start + 1);
    size = start + 1;
    zeros = 0;
    for (size_t i = 0; i < (b.n + 7) / 8; ++i) {
        if (size + 2 > SPS_MAX)
            return 0;
        if (zeros >= 2 && b.out[i] <= 3) {
            out[size++] = 3;
            zeros = 0;
        }
        out[size++] = b.out[i];
        zeros = b.out[i] ? 0 : zeros + 1;
    }
    *used = end;
    return size;
}
