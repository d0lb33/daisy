/* A 64-bit Direct3D 11 program whose shaders are not in the app: the app has to make them (w64/dxbc.c), and D3DReflect
   has to describe them. Methods are called by their place in the Windows method tables. */
typedef unsigned U; typedef unsigned long long U64; typedef unsigned char B;
#define API(t) __declspec(dllimport) t
API(U) D3D11CreateDevice(void *, int, void *, U, void *, U, U, void **, void *, void **);
API(U) D3DReflect(const void *, U64, const B *, void **);
API(void *) GetStdHandle(U);
API(int) WriteFile(void *, const void *, U, U *, void *);
API(void) ExitProcess(U);
API(void) Sleep(U);
int _fltused;
void *memset(void *d, int c, U64 n) { volatile B *p = d; while (n--) *p++ = (B)c; return d; }
void *memcpy(void *d, const void *s, U64 n) { volatile B *p = d; const B *q = s; while (n--) *p++ = *q++; return d; }
#include "made.h"       /* the four compiled shaders */

#define CALL(type, object, slot, ...) ((type (*)(void *, __VA_ARGS__))(*(void ***)(object))[slot])
#define CALL0(type, object, slot) ((type (*)(void *))(*(void ***)(object))[slot])
static void say(const char *s) { U n = 0, w; while (s[n]) n++; WriteFile(GetStdHandle((U)-12), s, n, &w, 0); }
static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

typedef struct { U version; const char *creator; U flags, buffers, bound, inputs, outputs, counts[31]; } shader_desc;
typedef struct { const char *name; U type, variables, size, flags; } buffer_desc;
typedef struct { const char *name; U start, size, flags; const float *value; U rest[4]; } variable_desc;
typedef struct { U class_, type, rows, columns, elements, members, offset; const char *name; } type_desc;
typedef struct { const char *name; U type, point, count, flags, returns, dimension, samples; } bind_desc;
typedef struct { const char *name; U index, reg, value, component; B mask, used; U stream, precision; } parameter_desc;
static const B reflection[16] = {0xa1, 0x6c, 0x53, 0x8d, 0xca, 0x0c, 0x56, 0x49, 0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84}, wrong[16] = {1};

static int described(void) {
    void *r = 0, *c; shader_desc d; buffer_desc b; variable_desc v; type_desc t; bind_desc n; parameter_desc p;
    if (!D3DReflect(pixel, sizeof pixel, wrong, &r) || r || !D3DReflect(pixel, 40, reflection, &r) || r) return 1;
    if (D3DReflect(pixel, sizeof pixel, reflection, &r) || !r) return 2;
    if (CALL(U, r, 3, shader_desc *)(r, &d) || d.version != 0x50 || d.buffers != 1 || d.bound != 1 || d.inputs != 2 || d.outputs != 1 || !d.counts[0]) return 3;
    c = CALL(void *, r, 5, const char *)(r, "Frame");
    if (CALL(U, c, 0, buffer_desc *)(c, &b) || !same(b.name, "Frame") || b.variables != 5 || b.size != 144) return 4;
    void *x = CALL(void *, c, 1, U)(c, 1);
    if (CALL(U, x, 0, variable_desc *)(x, &v) || !same(v.name, "turn") || v.start != 16 || v.size != 64 || !(v.flags & 2)) return 5;
    x = CALL0(void *, x, 1)(x);
    if (CALL(U, x, 0, type_desc *)(x, &t) || t.class_ != 2 || t.type != 3 || t.rows != 4 || t.columns != 4) return 6;
    x = CALL(void *, r, 10, const char *)(r, "scale");
    if (CALL(U, x, 0, variable_desc *)(x, &v) || v.start != 80 || !v.value || *v.value != 2.5f) return 7;
    x = CALL(void *, c, 2, const char *)(c, "pair"); x = CALL0(void *, x, 1)(x);
    if (CALL(U, x, 0, type_desc *)(x, &t) || t.elements != 3 || t.columns != 2) return 8;
    x = CALL(void *, c, 2, const char *)(c, "nothing");
    if (!x || !CALL(U, x, 0, variable_desc *)(x, &v)) return 9;             /* an object whose description fails */
    if (CALL(U, r, 6, U, bind_desc *)(r, 0, &n) || !same(n.name, "Frame") || n.point != 1 || !CALL(U, r, 6, U, bind_desc *)(r, 1, &n)) return 10;
    if (CALL(U, r, 7, U, parameter_desc *)(r, 1, &p) || !same(p.name, "TEXCOORD") || p.index != 1 || p.reg != 1 || p.mask != 3) return 11;
    if (CALL(U, r, 8, U, parameter_desc *)(r, 0, &p) || p.value != 64) return 12;
    if (CALL0(U, r, 2)(r)) return 13;
    U size[3];
    if (D3DReflect(compute, sizeof compute, reflection, &r) || CALL(U, r, 20, U *, U *, U *)(r, size, size + 1, size + 2) != 4 || size[0] != 4) return 14;
    CALL0(U, r, 2)(r);
    return 0;
}
static int drawn(void) {
    void *d = 0, *c = 0, *vs = 0, *ps = 0, *cs = 0, *other = 0, *target = 0, *copy = 0, *view = 0, *cb = 0, *out = 0, *uav = 0, *back = 0;
    if (D3D11CreateDevice(0, 1, 0, 0, 0, 0, 7, &d, 0, &c) || !d || !c) return 21;
    if (CALL(U, d, 12, const void *, U64, void *, void **)(d, vertex, sizeof vertex, 0, &vs) || CALL(U, d, 15, const void *, U64, void *, void **)(d, pixel, sizeof pixel, 0, &ps)
        || CALL(U, d, 18, const void *, U64, void *, void **)(d, compute, sizeof compute, 0, &cs) || CALL(U, d, 15, const void *, U64, void *, void **)(d, unused, sizeof unused, 0, &other)) return 22;
    U tex[11] = {64, 64, 1, 1, 28, 1, 0, 0, 0x20, 0, 0}, read[11] = {64, 64, 1, 1, 28, 1, 0, 3, 0, 0x20000, 0};
    if (CALL(U, d, 5, U *, void *, void **)(d, tex, 0, &target) || CALL(U, d, 5, U *, void *, void **)(d, read, 0, &copy) || CALL(U, d, 9, void *, void *, void **)(d, target, 0, &view)) return 23;
    struct { float colour[4], turn[16], scale; int count; float rest[14]; } frame = {{1, 0, 0.2f, 1}, {0, 0, 1, 0, 0.4f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, 1, 3};
    struct { const void *p; U pitch, slice; } data = {&frame, 0, 0}, got = {0};
    U buf[6] = {144, 0, 4, 0, 0, 0}, sb[6] = {16, 0, 0x80, 0, 0x40, 4}, rb[6] = {16, 3, 0, 0x20000, 0, 0};
    if (CALL(U, d, 3, U *, void *, void **)(d, buf, &data, &cb) || CALL(U, d, 3, U *, void *, void **)(d, sb, 0, &out) || CALL(U, d, 3, U *, void *, void **)(d, rb, 0, &back)) return 24;
    U ud[5] = {0, 1, 0, 4, 0}; if (CALL(U, d, 8, void *, U *, void **)(d, out, ud, &uav)) return 25;
    float black[4] = {0, 0, 0, 0}, port[6] = {0, 0, 64, 64, 0, 1};
    CALL(void, c, 50, void *, float *)(c, view, black); CALL(void, c, 33, U, void **, void *)(c, 1, &view, 0); CALL(void, c, 44, U, float *)(c, 1, port);
    CALL(void, c, 24, U)(c, 4); CALL(void, c, 11, void *, void *, U)(c, vs, 0, 0); CALL(void, c, 9, void *, void *, U)(c, ps, 0, 0);
    CALL(void, c, 16, U, U, void **)(c, 1, 1, &cb); CALL(void, c, 13, U, U)(c, 3, 0); CALL(void, c, 47, void *, void *)(c, copy, target);
    if (CALL(U, c, 14, void *, U, U, U, void *)(c, copy, 0, 1, 0, &got) || !got.p) return 26;
    const B *left = (const B *)got.p + 32 * (U64)got.pitch + 4 * 5, *right = (const B *)got.p + 32 * (U64)got.pitch + 4 * 60;
    if (left[0] != 255 || left[1] || left[2] != 51 || left[3] != 255) return 27;
    if (right[0] != 51 || right[1] != 102 || right[2] || right[3] != 255) return 28;
    CALL(void, c, 15, void *, U)(c, copy, 0);
    CALL(void, c, 69, void *, void *, U)(c, cs, 0, 0); CALL(void, c, 71, U, U, void **)(c, 1, 1, &cb); CALL(void, c, 68, U, U, void **, U *)(c, 0, 1, &uav, 0);
    CALL(void, c, 41, U, U, U)(c, 1, 1, 1); CALL(void, c, 47, void *, void *)(c, back, out);
    if (CALL(U, c, 14, void *, U, U, U, void *)(c, back, 0, 1, 0, &got) || !got.p) return 29;
    const U *n = got.p; if (n[0] || n[1] != 3 || n[2] != 9 || n[3] != 18) return 30;
    return 0;
}
void entry(void) {
    int f = described(); if (!f) f = drawn();
    char end[] = "shaders64: failed at 00\n"; end[21] += (char)(f / 10); end[22] += (char)(f % 10);
    say(f ? end : "shaders64: passed\n");
    Sleep(1000); ExitProcess((U)f);
}
