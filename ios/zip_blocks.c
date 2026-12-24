#include "zip_blocks.h"
#include <compression.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#if __has_include(<arm_neon.h>) && defined(__aarch64__)
#include <arm_neon.h>
#endif

__asm__(".linker_option \"-lcompression\"");   /* so no project has to list it */

/* What a block's bytes look like, so that LZFSE sees like next to like:
 *   SPLIT   records of `a` bytes: all first bytes, all second bytes, ... (tables, vertices, floats, BC7)
 *   STEP    the same, each byte as its difference from the record before (samples, coordinates, indices)
 *   SOUND   16-bit samples in `a` channels, each as its difference from a prediction of order `b`, low bytes then high
 *   MIDSIDE the same for stereo, as average and difference
 *   BC      8 or 16 byte texture blocks: the end colors by byte, the pixel indices together
 * The number in a file is the row here: only ever add rows at the end. */
enum { PLAIN, SPLIT, STEP, SOUND, MIDSIDE, BC };
static const struct { uint8_t kind, a, b; } layouts[DAISY_LAYOUTS] = {
    {PLAIN, 0, 0}, {SPLIT, 2, 0}, {SPLIT, 4, 0}, {SPLIT, 8, 0}, {SPLIT, 12, 0}, {SPLIT, 16, 0},
    {STEP, 2, 0}, {STEP, 4, 0}, {STEP, 8, 0}, {STEP, 12, 0}, {STEP, 16, 0}, {STEP, 1, 0}, {STEP, 3, 0},
    {SOUND, 1, 1}, {SOUND, 1, 2}, {SOUND, 1, 3}, {SOUND, 2, 1}, {SOUND, 2, 2}, {SOUND, 2, 3},
    {MIDSIDE, 2, 1}, {MIDSIDE, 2, 2}, {MIDSIDE, 2, 3}, {BC, 8, 0}, {BC, 16, 0},
};

struct daisy_block_room { uint8_t packed[DAISY_BLOCK], laid[DAISY_BLOCK], best[DAISY_BLOCK]; void *scratch; };
daisy_block_room *daisy_block_room_new(void) {
    daisy_block_room *r = malloc(sizeof *r);
    size_t e = compression_encode_scratch_buffer_size(COMPRESSION_LZFSE), d = compression_decode_scratch_buffer_size(COMPRESSION_LZFSE);
    if (r && !(r->scratch = malloc(e > d ? e : d))) { free(r); r = NULL; }
    return r;
}
void daisy_block_room_free(daisy_block_room *r) { if (r) free(r->scratch); free(r); }
void *daisy_block_packed(daisy_block_room *r) { return r->packed; }

static uint16_t get16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static uint16_t fold(uint16_t d) { return (uint16_t)(d << 1) ^ (uint16_t)((int16_t)d >> 15); }       /* small steps either way: small numbers */
static uint16_t unfold(uint16_t z) { return (uint16_t)((z >> 1) ^ (uint16_t)-(z & 1)); }

/* h: the last three values. All sums wrap at 16 bits, which is what makes every layout reversible for any bytes. */
static inline uint16_t guess(const uint16_t *h, int order) {
    return (uint16_t)(order == 1 ? h[0] : order == 2 ? 2 * h[0] - h[1] : 3 * h[0] - 3 * h[1] + h[2]);
}
static inline void sound(int undo, const uint8_t *in, uint8_t *out, size_t n, int channels, int order) {
    size_t each = n / 2 / (size_t)channels, all = each * (size_t)channels;
    for (int c = 0; c < channels; c++) {
        uint16_t h[3] = {0};
        const uint8_t *low = in + (size_t)c * each, *high = low + all;
        for (size_t i = 0; i < each; i++) {
            uint16_t p = guess(h, order), v;
            size_t at = 2 * (i * (size_t)channels + (size_t)c);
            if (undo) put16(out + at, v = (uint16_t)(p + unfold((uint16_t)(low[i] | high[i] << 8))));
            else {
                uint16_t d = fold((uint16_t)((v = get16(in + at)) - p));
                out[(size_t)c * each + i] = (uint8_t)d;
                out[(size_t)c * each + all + i] = (uint8_t)(d >> 8);
            }
            h[2] = h[1]; h[1] = h[0]; h[0] = v;
        }
    }
    memcpy(out + 2 * all, in + 2 * all, n - 2 * all);
}
static void midside(int undo, uint8_t *p, size_t n) {
    for (size_t i = 0; i + 4 <= n; i += 4) {
        uint16_t a = get16(p + i), b = get16(p + i + 2);
        if (undo) { uint16_t r = (uint16_t)(a - (uint16_t)((int16_t)b >> 1)); put16(p + i, (uint16_t)(b + r)); put16(p + i + 2, r); }
        else { uint16_t s = (uint16_t)(a - b); put16(p + i, (uint16_t)(b + (uint16_t)((int16_t)s >> 1))); put16(p + i + 2, s); }
    }
}

static void lay(int l, const uint8_t *in, uint8_t *out, size_t n, uint8_t *tmp) {
    size_t w = layouts[l].a, rows;
    switch (layouts[l].kind) {
    case PLAIN: memcpy(out, in, n); return;
    case SPLIT: case STEP:
        rows = n / w;
        for (size_t k = 0; k < w; k++) {
            uint8_t last = 0, *o = out + k * rows;
            if (layouts[l].kind == SPLIT) for (size_t i = 0; i < rows; i++) o[i] = in[i * w + k];
            else for (size_t i = 0; i < rows; i++) { uint8_t v = in[i * w + k]; o[i] = (uint8_t)(v - last); last = v; }
        }
        memcpy(out + rows * w, in + rows * w, n - rows * w);
        return;
    case MIDSIDE:
        memcpy(tmp, in, n);
        midside(0, tmp, n);
        in = tmp;                                       /* fall through */
    case SOUND: sound(0, in, out, n, (int)w, layouts[l].b); return;
    case BC:
        rows = n / w;
        for (size_t i = 0; i < rows; i++, in += w) {
            size_t c = w - 8;                           /* 16: alpha comes first, its two ends then 6 bytes of indices */
            if (c) { out[i] = in[0]; out[rows + i] = in[1]; memcpy(out + 2 * rows + 6 * i, in + 2, 6); }
            for (size_t k = 0; k < 4; k++) out[(c + k) * rows + i] = in[c + k];
            memcpy(out + (c + 4) * rows + 4 * i, in + c + 4, 4);
        }
        memcpy(out + rows * w, in, n - rows * w);
    }
}

static void unsplit(const uint8_t *in, uint8_t *out, size_t rows, size_t w) {
    size_t i = 0;
#ifdef __ARM_NEON
    if (w == 2) for (; i + 16 <= rows; i += 16) vst2q_u8(out + 2 * i, ((uint8x16x2_t){{vld1q_u8(in + i), vld1q_u8(in + rows + i)}}));
    if (w == 4) for (; i + 16 <= rows; i += 16)
        vst4q_u8(out + 4 * i, ((uint8x16x4_t){{vld1q_u8(in + i), vld1q_u8(in + rows + i), vld1q_u8(in + 2 * rows + i), vld1q_u8(in + 3 * rows + i)}}));
    if (w == 8 || w == 16) for (; i + 16 <= rows; i += 16) {      /* pairs, then pairs of pairs, ... */
        uint8x16_t a[16], b[16];
        for (size_t k = 0; k < w; k++) a[k] = vld1q_u8(in + k * rows + i);
        for (size_t half = w / 2; half; half /= 2) {
            for (size_t k = 0; k < w / 2; k++) { b[2 * k] = vzip1q_u8(a[k], a[k + w / 2]); b[2 * k + 1] = vzip2q_u8(a[k], a[k + w / 2]); }
            memcpy(a, b, w * sizeof *a);
        }
        for (size_t k = 0; k < w; k++) vst1q_u8(out + w * i + 16 * k, a[k]);
    }
#endif
    for (; i < rows; i++) for (size_t k = 0; k < w; k++) out[i * w + k] = in[k * rows + i];
}
static void unlay(int l, uint8_t *in, uint8_t *out, size_t n) {
    size_t w = layouts[l].a, rows;
    switch (layouts[l].kind) {
    case SPLIT: case STEP:
        rows = n / w;
        if (layouts[l].kind == STEP) for (size_t k = 0; k < w; k++) {
            uint8_t last = 0, *p = in + k * rows;
            for (size_t i = 0; i < rows; i++) p[i] = last = (uint8_t)(last + p[i]);
        }
        unsplit(in, out, rows, w);
        memcpy(out + rows * w, in + rows * w, n - rows * w);
        return;
    case SOUND: case MIDSIDE:                           /* written out, so that each is a tight loop */
        if (w == 1) { if (layouts[l].b == 1) sound(1, in, out, n, 1, 1); else if (layouts[l].b == 2) sound(1, in, out, n, 1, 2); else sound(1, in, out, n, 1, 3); }
        else { if (layouts[l].b == 1) sound(1, in, out, n, 2, 1); else if (layouts[l].b == 2) sound(1, in, out, n, 2, 2); else sound(1, in, out, n, 2, 3); }
        if (layouts[l].kind == MIDSIDE) midside(1, out, n);
        return;
    case BC:
        rows = n / w;
        for (size_t i = 0; i < rows; i++, out += w) {
            size_t c = w - 8;
            if (c) { out[0] = in[i]; out[1] = in[rows + i]; memcpy(out + 2, in + 2 * rows + 6 * i, 6); }
            for (size_t k = 0; k < 4; k++) out[c + k] = in[(c + k) * rows + i];
            memcpy(out + c + 4, in + (c + 4) * rows + 4 * i, 4);
        }
        memcpy(out, in + rows * w, n - rows * w);
    }
}

size_t daisy_block_pack(daisy_block_room *r, const void *in, size_t n, void *out, daisy_block *b) {
    *b = (daisy_block){.crc = (uint32_t)crc32(0, in, (uInt)n), .layout = DAISY_BLOCK_RAW};
    size_t least = n - n / 32;                          /* less than that is not worth unpacking it each time */
    for (int l = 0; l < DAISY_LAYOUTS; l++) {
        const uint8_t *from = in;
        if (layouts[l].kind != PLAIN) { lay(l, in, r->laid, n, r->packed); from = r->laid; }
        size_t got = compression_encode_buffer(r->best, least, from, n, r->scratch, COMPRESSION_LZFSE);
        if (!got || got >= least) continue;
        least = got;
        b->layout = (uint8_t)l;
        memcpy(out, r->best, got);
    }
    if (b->layout == DAISY_BLOCK_RAW) memcpy(out, in, least = n);
    b->packed = (uint32_t)least;
    return least;
}

int daisy_block_unpack(daisy_block_room *r, const daisy_block *b, const void *in, void *out, size_t n) {
    if (b->layout == DAISY_BLOCK_RAW) { if (b->packed != n) return 0; if (in != out) memcpy(out, in, n); }
    else {
        if (b->layout >= DAISY_LAYOUTS) return 0;
        int plain = layouts[b->layout].kind == PLAIN;
        if (compression_decode_buffer(plain ? out : r->laid, n, in, b->packed, r->scratch, COMPRESSION_LZFSE) != n) return 0;
        if (!plain) unlay(b->layout, r->laid, out, n);
    }
    return crc32(0, out, (uInt)n) == b->crc;
}

int daisy_blocks_valid(const daisy_blocks *h, const daisy_block *b, uint64_t bytes) {
    if (memcmp(h->magic, DAISY_BLOCKS_MAGIC, 8) || h->block != DAISY_BLOCK || h->size > (uint64_t)h->count * h->block ||
        h->size + h->block <= (uint64_t)h->count * h->block) return 0;
    uint64_t sum = sizeof *h + (uint64_t)h->count * sizeof *b;
    if (!b) return sum <= bytes;
    for (uint32_t i = 0; i < h->count; i++) {
        uint64_t n = i + 1 < h->count ? h->block : h->size - (uint64_t)i * h->block;
        if (!b[i].packed || b[i].packed > n || (b[i].layout == DAISY_BLOCK_RAW ? b[i].packed != n : b[i].layout >= DAISY_LAYOUTS)) return 0;
        sum += b[i].packed;
    }
    return sum == bytes;
}
