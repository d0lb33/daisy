/* D3DX 9: pictures in memory into a surface or a volume (D3DXLoadSurfaceFromMemory, D3DXLoadVolumeFromMemory), and the
 * small helpers around shaders and buffers. The destination is locked through the program's own Direct3D 9 objects, so
 * the runtime uploads it as if the program had written it. */
#include "pe2.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INVALIDCALL 0x8876086cu
#define E_FAIL_ 0x80004005u
enum { F_NONE = 1, F_POINT = 2 };

static uint32_t call(const char *iface, const char *m, uint32_t *args) {
    pe2_fn f = pe2_native_fn(iface, m); return f ? (uint32_t)f(args) : INVALIDCALL;
}

/* ---- formats: bytes of a texel, or of a 4x4 block */
static int block_bytes(uint32_t f) { return f == 0x31545844 ? 8 : f == 0x32545844 || f == 0x33545844 || f == 0x34545844 || f == 0x35545844 ? 16 : 0; }
static int texel_bytes(uint32_t f) {
    switch (f) {
        case 28: case 50: return 1;
        case 23: case 24: case 25: case 26: case 51: case 81: case 111: return 2;
        case 20: return 3;
        case 21: case 22: case 31: case 32: case 33: case 34: case 35: case 112: case 114: return 4;
        case 36: case 113: case 115: return 8;
        case 116: return 16;
    }
    return 0;
}
static float from_half(uint16_t h) {
    int e = h >> 10 & 31, m = h & 1023; float v = e ? e == 31 ? 65504.f : ldexpf(1024 + m, e - 25) : ldexpf(m, -24); return h >> 15 ? -v : v;
}
static uint16_t to_half(float v) {
    uint16_t s = v < 0 ? 0x8000 : 0; v = fabsf(v); if (!(v < 65504.f)) return s | 0x7bff;
    if (v < ldexpf(1, -14)) return s | (uint16_t)lrintf(ldexpf(v, 24));
    int e; float m = frexpf(v, &e); return s + (uint16_t)(((e + 14) << 10) + (int)lrintf((m * 2 - 1) * 1024));
}
static float un(uint32_t v, int shift, int bits) { uint32_t m = (1u << bits) - 1; return (float)(v >> shift & m) / m; }
static uint32_t up(float v, int shift, int bits) { uint32_t m = (1u << bits) - 1; return (uint32_t)lrintf((v > 1 ? 1 : v > 0 ? v : 0) * m) << shift; }
static void load(uint32_t f, const uint8_t *p, float *o) {      /* red, green, blue, alpha */
    uint32_t v = 0; uint16_t w[4]; int n = texel_bytes(f); if (n <= 4) memcpy(&v, p, n); else memcpy(w, p, 8);
    o[0] = o[1] = o[2] = 0; o[3] = 1;
    switch (f) {
        case 21: o[3] = un(v, 24, 8); /* fallthrough */
        case 20: case 22: o[0] = un(v, 16, 8); o[1] = un(v, 8, 8); o[2] = un(v, 0, 8); break;
        case 32: o[3] = un(v, 24, 8); /* fallthrough */
        case 33: o[0] = un(v, 0, 8); o[1] = un(v, 8, 8); o[2] = un(v, 16, 8); break;
        case 23: o[0] = un(v, 11, 5); o[1] = un(v, 5, 6); o[2] = un(v, 0, 5); break;
        case 25: o[3] = un(v, 15, 1); /* fallthrough */
        case 24: o[0] = un(v, 10, 5); o[1] = un(v, 5, 5); o[2] = un(v, 0, 5); break;
        case 26: o[3] = un(v, 12, 4); o[0] = un(v, 8, 4); o[1] = un(v, 4, 4); o[2] = un(v, 0, 4); break;
        case 28: o[3] = un(v, 0, 8); break;
        case 31: o[3] = un(v, 30, 2); o[0] = un(v, 0, 10); o[1] = un(v, 10, 10); o[2] = un(v, 20, 10); break;
        case 35: o[3] = un(v, 30, 2); o[2] = un(v, 0, 10); o[1] = un(v, 10, 10); o[0] = un(v, 20, 10); break;
        case 34: o[0] = (v & 0xffff) / 65535.f; o[1] = (v >> 16) / 65535.f; o[2] = 1; break;
        case 36: for (int i = 0; i < 4; i++) o[i] = w[i] / 65535.f; break;
        case 50: o[0] = o[1] = o[2] = un(v, 0, 8); break;
        case 51: o[0] = o[1] = o[2] = un(v, 0, 8); o[3] = un(v, 8, 8); break;
        case 81: o[0] = o[1] = o[2] = (v & 0xffff) / 65535.f; break;
        case 111: o[0] = from_half(v); o[1] = o[2] = 1; break;
        case 112: o[0] = from_half(v); o[1] = from_half(v >> 16); o[2] = 1; break;
        case 113: for (int i = 0; i < 4; i++) o[i] = from_half(w[i]); break;
        case 114: memcpy(o, p, 4); o[1] = o[2] = 1; break;
        case 115: memcpy(o, p, 8); o[2] = 1; break;
        case 116: memcpy(o, p, 16); break;
    }
}
static void store(uint32_t f, const float *c, uint8_t *p) {
    uint32_t v = 0; uint16_t w[4]; int n = texel_bytes(f); float grey = c[0] * .2125f + c[1] * .7154f + c[2] * .0721f;
    switch (f) {
        case 20: case 21: case 22: v = up(f == 22 ? 1 : c[3], 24, 8) | up(c[0], 16, 8) | up(c[1], 8, 8) | up(c[2], 0, 8); break;
        case 32: case 33: v = up(f == 33 ? 1 : c[3], 24, 8) | up(c[2], 16, 8) | up(c[1], 8, 8) | up(c[0], 0, 8); break;
        case 23: v = up(c[0], 11, 5) | up(c[1], 5, 6) | up(c[2], 0, 5); break;
        case 24: case 25: v = up(f == 24 ? 1 : c[3], 15, 1) | up(c[0], 10, 5) | up(c[1], 5, 5) | up(c[2], 0, 5); break;
        case 26: v = up(c[3], 12, 4) | up(c[0], 8, 4) | up(c[1], 4, 4) | up(c[2], 0, 4); break;
        case 28: v = up(c[3], 0, 8); break;
        case 31: v = up(c[3], 30, 2) | up(c[2], 20, 10) | up(c[1], 10, 10) | up(c[0], 0, 10); break;
        case 35: v = up(c[3], 30, 2) | up(c[0], 20, 10) | up(c[1], 10, 10) | up(c[2], 0, 10); break;
        case 34: v = up(c[0], 0, 16) | up(c[1], 16, 16); break;
        case 36: for (int i = 0; i < 4; i++) w[i] = (uint16_t)up(c[i], 0, 16); memcpy(p, w, 8); return;
        case 50: v = up(grey, 0, 8); break;
        case 51: v = up(grey, 0, 8) | up(c[3], 8, 8); break;
        case 81: v = up(grey, 0, 16); break;
        case 111: v = to_half(c[0]); break;
        case 112: v = to_half(c[0]) | (uint32_t)to_half(c[1]) << 16; break;
        case 113: for (int i = 0; i < 4; i++) w[i] = to_half(c[i]); memcpy(p, w, 8); return;
        case 114: case 115: case 116: memcpy(p, c, n); return;
    }
    memcpy(p, &v, n);
}
static void unblock(uint32_t f, const uint8_t *b, float out[16][4]) {      /* DXT1 to DXT5 */
    const uint8_t *cb = block_bytes(f) == 16 ? b + 8 : b; uint16_t c0, c1; uint32_t bits; memcpy(&c0, cb, 2); memcpy(&c1, cb + 2, 2); memcpy(&bits, cb + 4, 4);
    float c[4][4]; uint8_t t[2]; memcpy(t, &c0, 2); load(23, t, c[0]); memcpy(t, &c1, 2); load(23, t, c[1]);
    int four = c0 > c1 || cb != b;
    for (int k = 0; k < 4; k++) { c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2; c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0; }
    for (int i = 0; i < 16; i++) memcpy(out[i], c[bits >> 2 * i & 3], 16);
    if (cb == b) return;
    if (f == 0x32545844 || f == 0x33545844) { for (int i = 0; i < 16; i++) out[i][3] = (b[i / 2] >> (i & 1) * 4 & 15) / 15.f; return; }
    uint64_t ab; memcpy(&ab, b, 8); ab >>= 16; float al[8] = {b[0] / 255.f, b[1] / 255.f};
    for (int i = 1; i < 7; i++) al[i + 1] = b[0] > b[1] ? ((7 - i) * al[0] + i * al[1]) / 7 : i < 5 ? ((5 - i) * al[0] + i * al[1]) / 5 : i == 5 ? 0 : 1;
    for (int i = 0; i < 16; i++) out[i][3] = al[ab >> 3 * i & 7];
}
static float *unpack(uint32_t f, const uint8_t *src, uint32_t pitch, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, uint32_t key) {
    float *o = malloc((size_t)w * h * 16); int bb = block_bytes(f), tb = texel_bytes(f);
    for (uint32_t y = 0; o && y < h; y++) for (uint32_t x = 0; x < w; x++) {
        float *c = o + ((size_t)y * w + x) * 4; uint32_t sx = x0 + x, sy = y0 + y;
        if (bb) {
            static __thread float block[16][4]; if (!x || !(sx & 3)) unblock(f, src + sy / 4 * pitch + sx / 4 * bb, block);
            memcpy(c, block[(sy & 3) * 4 + (sx & 3)], 16);
        } else load(f, src + (size_t)sy * pitch + sx * tb, c);
        if (key) { uint8_t t[4]; store(21, c, t); if (!memcmp(t, &key, 4)) memset(c, 0, 16); }
    }
    return o;
}
/* the average of what a texel covers when a picture shrinks, a blend of its neighbours when it grows */
static void sample(const float *s, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh, uint32_t x, uint32_t y, uint32_t filter, float *o) {
    if (filter == F_POINT || (sw == dw && sh == dh)) { memcpy(o, s + ((size_t)(y * (uint64_t)sh / dh) * sw + x * (uint64_t)sw / dw) * 4, 16); return; }
    float rx = (float)sw / dw, ry = (float)sh / dh, wx = rx > 1 ? rx : 1, wy = ry > 1 ? ry : 1, cx = (x + .5f) * rx, cy = (y + .5f) * ry, sum = 0;
    memset(o, 0, 16);
    for (int j = (int)floorf(cy - wy / 2); j < cy + wy / 2; j++) for (int i = (int)floorf(cx - wx / 2); i < cx + wx / 2; i++) {
        float ax = fminf(i + 1, cx + wx / 2) - fmaxf(i, cx - wx / 2), ay = fminf(j + 1, cy + wy / 2) - fmaxf(j, cy - wy / 2), a = ax * ay; if (ax <= 0 || ay <= 0) continue;
        int u = i < 0 ? 0 : i >= (int)sw ? (int)sw - 1 : i, v = j < 0 ? 0 : j >= (int)sh ? (int)sh - 1 : j; const float *c = s + ((size_t)v * sw + u) * 4;
        for (int k = 0; k < 4; k++) o[k] += c[k] * a; sum += a;
    }
    for (int k = 0; k < 4; k++) o[k] /= sum;
}
/* one picture: src's part (x, y, w, h) into dst, which starts at the place to write */
static uint32_t copy(uint32_t df, uint8_t *dst, uint32_t dp, uint32_t dw, uint32_t dh, uint32_t sf, const uint8_t *src, uint32_t sp, const uint32_t *r, uint32_t filter, uint32_t key) {
    uint32_t sw = r[2], sh = r[3]; int bb = block_bytes(df), tb = texel_bytes(df); filter &= 0xffff;
    if (filter == F_NONE) { if (sw > dw) sw = dw; if (sh > dh) sh = dh; dw = sw; dh = sh; }
    if (df == sf && sw == dw && sh == dh && !key && !(bb && ((r[0] | r[1]) & 3))) {
        uint32_t rows = bb ? (dh + 3) / 4 : dh, n = bb ? (dw + 3) / 4 * bb : dw * tb; src += bb ? r[1] / 4 * sp + r[0] / 4 * bb : r[1] * sp + r[0] * tb;
        if (bb || tb) { for (uint32_t y = 0; y < rows; y++) memcpy(dst + (size_t)y * dp, src + (size_t)y * sp, n); return 0; }
    }
    if (!tb || !(block_bytes(sf) || texel_bytes(sf))) {
        static int said; if (!said++) fprintf(stderr, "d3dx9: a picture of format %#x cannot go into one of format %#x yet\n", sf, df);
        return E_FAIL_;
    }
    float *s = unpack(sf, src, sp, r[0], r[1], sw, sh, key), c[4]; if (!s) return 0x8007000eu;
    for (uint32_t y = 0; y < dh; y++) for (uint32_t x = 0; x < dw; x++) { sample(s, sw, sh, dw, dh, x, y, filter, c); store(df, c, dst + (size_t)y * dp + x * tb); }
    free(s); return 0;
}

NATIVE(d3dx9, D3DXLoadSurfaceFromMemory, 10) {      /* surface, palette, rect, memory, format, pitch, palette, rect, filter, key */
    const int32_t *dr = a[2] ? P(a[2]) : 0, *sr = a[7] ? P(a[7]) : 0; if (!a[0] || !a[3] || !sr) return INVALIDCALL;
    uint32_t *t = lo_alloc(48, 1), d[2] = {a[0], A32(t)}, r = call("D3DSurface.dll", "GetDesc", d);
    uint32_t df = t[0], w = t[6], h = t[7], src[4] = {sr[0], sr[1], sr[2] - sr[0], sr[3] - sr[1]};
    if (!r && (sr[0] < 0 || sr[1] < 0 || sr[2] <= sr[0] || sr[3] <= sr[1] || (dr && (dr[0] < 0 || dr[1] < 0 || dr[2] <= dr[0] || dr[3] <= dr[1] || dr[2] > (int32_t)w || dr[3] > (int32_t)h)))) r = INVALIDCALL;
    if (!r) {
        uint32_t l[4] = {a[0], A32(t), a[2], 0};
        if (!(r = call("D3DSurface.dll", "LockRect", l))) {
            r = copy(df, P(t[1]), t[0], dr ? dr[2] - dr[0] : w, dr ? dr[3] - dr[1] : h, a[4], P(a[3]), a[5], src, a[8], a[9]);
            uint32_t u[1] = {a[0]}; call("D3DSurface.dll", "UnlockRect", u);
        }
    }
    lo_free(t); return r;
}
NATIVE(d3dx9, D3DXLoadVolumeFromMemory, 11) {      /* volume, palette, box, memory, format, row pitch, slice pitch, palette, box, filter, key */
    const uint32_t *db = a[2] ? P(a[2]) : 0, *sb = a[8] ? P(a[8]) : 0; if (!a[0] || !a[3] || !sb) return INVALIDCALL;
    uint32_t *t = lo_alloc(48, 1), d[2] = {a[0], A32(t)}, r = call("D3DVolume.dll", "GetDesc", d);
    uint32_t df = t[0], w = db ? db[2] - db[0] : t[4], h = db ? db[3] - db[1] : t[5], n = db ? db[5] - db[4] : t[6];
    uint32_t src[4] = {sb[0], sb[1], sb[2] - sb[0], sb[3] - sb[1]}, sn = sb[5] - sb[4];
    if (!r && (sb[2] <= sb[0] || sb[3] <= sb[1] || sb[5] <= sb[4])) r = INVALIDCALL;
    if (!r) {
        uint32_t l[4] = {a[0], A32(t), a[2], 0};
        if (!(r = call("D3DVolume.dll", "LockBox", l))) {
            for (uint32_t z = 0; z < n && !r; z++) {        /* the nearest slice when the depths differ */
                if ((a[9] & 0xffff) == F_NONE && z >= sn) break;
                uint32_t from = sb[4] + ((a[9] & 0xffff) == F_NONE ? z : (uint32_t)(z * (uint64_t)sn / n));
                r = copy(df, (uint8_t *)P(t[2]) + (size_t)z * t[1], t[0], w, h, a[4], (uint8_t *)P(a[3]) + (size_t)from * a[6], a[5], src, a[9], a[10]);
            }
            uint32_t u[1] = {a[0]}; call("D3DVolume.dll", "UnlockBox", u);
        }
    }
    lo_free(t); return r;
}

/* ---- ID3DXBuffer, and the size of a shader's code */
static const char *BUFFER_M[] = {"QueryInterface", "AddRef", "Release", "GetBufferPointer", "GetBufferSize"};
NATIVE(d3dx9, D3DXCreateBuffer, 2) {
    static uint32_t vt; if (!vt) vt = com_vtable("ID3DXBuffer", BUFFER_M, 5);
    if (!a[1]) return INVALIDCALL;
    uint32_t *o = com_new(vt, 16); o[2] = A32(lo_alloc(a[0] ? a[0] : 1, 1)); o[3] = a[0]; *(uint32_t *)P(a[1]) = A32(o); return 0;
}
COM(ID3DXBuffer, QueryInterface, 3) { *(uint32_t *)P(a[2]) = a[0]; ((uint32_t *)P(a[0]))[1]++; return 0; }
COM(ID3DXBuffer, AddRef, 1) { return ++((uint32_t *)P(a[0]))[1]; }
COM(ID3DXBuffer, Release, 1) { uint32_t *o = P(a[0]); if (--o[1]) return o[1]; lo_free(P(o[2])); lo_free(o); return 0; }
COM(ID3DXBuffer, GetBufferPointer, 1) { return ((uint32_t *)P(a[0]))[2]; }
COM(ID3DXBuffer, GetBufferSize, 1) { return ((uint32_t *)P(a[0]))[3]; }
NATIVE(d3dx9, D3DXGetShaderSize, 1) {
    const uint32_t *p = a[0] ? P(a[0]) : 0; if (!p) return 0; uint32_t n = 1;
    while (p[n] != 0xffff) n += (p[n] & 0xffff) == 0xfffe ? 1 + (p[n] >> 16 & 0x7fff) : (p[0] & 0xffff) >= 0x200 ? 1 + (p[n] >> 24 & 15) : 1;      /* comments, then instructions with their length */
    return 4 * (n + 1);
}
NATIVE(d3dx9, D3DXDebugMute, 1) { return 0; }
