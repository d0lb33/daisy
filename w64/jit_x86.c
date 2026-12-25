/* The instructions w64/jit.c knows: taking one apart, and running it in C on the thread's cpu_t. */
#ifdef DAISY_JIT
#include "jit.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------------- one instruction, taken apart */
enum { M = 1, IB = 2, IZ = 4, REL8 = 8, REL32 = 16, BYTE = 32, IW = 64, D64 = 128, OK = 256 };   /* D64: 64-bit without REX.W */
static int form1(uint8_t b) {
    if (b < 0x40 && (b & 7) < 6) return OK | ((b & 7) < 4 ? M : (b & 7) == 4 ? IB : IZ) | ((b & 1) ? 0 : BYTE);
    if (b >= 0x50 && b < 0x60) return OK | D64;
    if (b >= 0x70 && b < 0x80) return OK | REL8;
    if (b >= 0xb0 && b < 0xb8) return OK | BYTE | IB;
    if (b >= 0xb8 && b < 0xc0) return OK;         /* its immediate can be 64 bits: jit_decode() */
    switch (b) {
    case 0x63: case 0x89: case 0x8b: case 0x8d: case 0x85: case 0x87: case 0xd1: case 0xd3: case 0xf7: return OK | M;
    case 0x84: case 0x86: case 0x88: case 0x8a: case 0xd0: case 0xd2: case 0xf6: case 0xfe: return OK | M | BYTE;
    case 0x68: return OK | IZ | D64; case 0x6a: return OK | IB | D64;
    case 0x69: case 0x81: case 0xc7: return OK | M | IZ; case 0x6b: case 0x83: case 0xc1: return OK | M | IB;
    case 0x80: case 0xc0: case 0xc6: return OK | M | IB | BYTE;
    case 0x8f: return OK | M | D64; case 0xff: return OK | M;
    case 0xa8: return OK | IB | BYTE; case 0xa9: return OK | IZ;
    case 0xa4: case 0xaa: case 0xa6: case 0xac: case 0xae: return OK | BYTE; case 0xa5: case 0xab: case 0xa7: case 0xad: case 0xaf: case 0xcc: return OK;
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: case 0x98: case 0x99: return OK;
    case 0x9c: case 0x9d: case 0xc3: case 0xc9: return OK | D64; case 0xc2: return OK | IW | D64;
    case 0xe8: case 0xe9: return OK | REL32; case 0xeb: return OK | REL8;
    case 0xf5: case 0xf8: case 0xf9: case 0xfc: case 0xfd: return OK;
    }
    return 0;
}
static int form2(uint8_t b) {
    if ((b >= 0x40 && b < 0x50) || b == 0x1f || b == 0x18 || b == 0x0d) return OK | M;
    if (b >= 0x80 && b < 0x90) return OK | REL32;
    if (b >= 0x90 && b < 0xa0) return OK | M | BYTE;
    if (b >= 0xc8 && b < 0xd0) return OK;
    if ((b >= 0x60 && b < 0x6e) || (b >= 0x74 && b < 0x77) || (b >= 0xd0 && b != 0xf0 && b != 0xf7 && b != 0xff)) return OK | M;
    if (b >= 0x70 && b < 0x74) return OK | M | IB;
    switch (b) {
    case 0x0b: return OK; case 0xc2: case 0xc4: case 0xc5: case 0xc6: return OK | M | IB;
    case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x2b: case 0x50: case 0x52: case 0x53: case 0x55: case 0x56: case 0x5b: case 0x5d: case 0x5f:
    case 0x7c: case 0x7d: case 0xae: case 0xb8: case 0xc3: return OK | M;
    case 0x31: case 0xa2: return OK;
    case 0xa3: case 0xab: case 0xb3: case 0xbb: case 0xaf: case 0xb1: case 0xb6: case 0xb7: case 0xbe: case 0xbf: case 0xc1:
    case 0xbc: case 0xbd: case 0xa5: case 0xad: case 0xc7: return OK | M;
    case 0xb0: case 0xc0: return OK | M | BYTE;
    case 0xba: case 0xa4: case 0xac: return OK | M | IB;
    case 0x10: case 0x11: case 0x28: case 0x29: case 0x6f: case 0x7f: case 0x6e: case 0x7e: case 0xd6: case 0xef: case 0x57:
    case 0x54: case 0x58: case 0x59: case 0x5c: case 0x5e: case 0x51: case 0x2a: case 0x2c: case 0x2d: case 0x2e: case 0x2f: case 0x5a: return OK | M;
    }
    return 0;
}
/* 0f 38 and 0f 3a: one bit for each byte supported, all with 66 in front */
static int form3(int map, uint8_t b, const ins *i) {
    static const uint8_t a[] = {0x00, 0x01, 0x02, 0x04, 0x05, 0x06, 0x0b, 0x10, 0x14, 0x15, 0x17, 0x1c, 0x1d, 0x1e, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2a, 0x2b,
                                0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40},
                         c[] = {0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x14, 0x15, 0x16, 0x17, 0x20, 0x21, 0x22, 0x40};
    if (!i->pre66 || i->rep) return 0;
    return map == 0x200 ? memchr(a, b, sizeof a) ? OK | M : 0 : memchr(c, b, sizeof c) ? OK | M | IB : 0;
}
int jit_decode(uint64_t pc, ins *i) {
    const uint8_t *s = (const uint8_t *)(uintptr_t)pc, *p = s;
    memset(i, 0, sizeof *i); i->pc = pc; i->base = i->index = -1;
    for (;; p++) {
        if (p - s > 14) return 0;
        if (*p == 0x66) i->pre66 = 1; else if (*p == 0xf2 || *p == 0xf3) i->rep = *p; else if (*p == 0xf0) i->lock = 1;
        else if (*p == 0x65) i->gs = 1; else if (*p == 0x64) i->fs = 1; else if (*p == 0x2e || *p == 0x3e || *p == 0x26 || *p == 0x36) ; else break;
    }
    if ((*p & 0xf0) == 0x40) i->rex = *p++;
    int f; uint8_t b = *p++;
    if (b == 0x0f) { b = *p++; int map = b == 0x38 ? 0x200 : b == 0x3a ? 0x300 : 0x100; if (map > 0x100) b = *p++; i->op = (uint16_t)(map | b); f = map == 0x100 ? form2(b) : form3(map, b, i); } else { i->op = b; f = form1(b); }
    if (!f || i->fs) return 0;
    int w = i->rex >> 3 & 1;
    if (f & M) {
        uint8_t m = *p++; int mod = m >> 6, rm = m & 7; i->reg = (m >> 3 & 7) | (i->rex >> 2 & 1) << 3;
        if (mod == 3) i->rm = rm | (i->rex & 1) << 3;
        else {
            i->mem = 1;
            if (rm == 4) {
                uint8_t q = *p++; int x = (q >> 3 & 7) | (i->rex >> 1 & 1) << 3;
                if (x != 4) { i->index = x; i->scale = q >> 6; }
                if ((q & 7) == 5 && !mod) { int32_t d; memcpy(&d, p, 4); p += 4; i->disp = d; } else i->base = (q & 7) | (i->rex & 1) << 3;
            } else if (rm == 5 && !mod) { int32_t d; memcpy(&d, p, 4); p += 4; i->disp = d; i->rip = 1; }
            else i->base = rm | (i->rex & 1) << 3;
            if (mod == 1) i->disp = (int8_t)*p++;
            if (mod == 2) { int32_t d; memcpy(&d, p, 4); p += 4; i->disp = d; }
        }
    }
    int g = i->reg & 7;
    if (i->op == 0xff && (g == 2 || g == 4 || g == 6)) f |= D64;
    if ((i->op == 0xf6 || i->op == 0xf7) && g < 2) f |= i->op & 1 ? IZ : IB;
    i->sz = f & BYTE ? 0 : w ? 3 : i->pre66 ? 1 : f & D64 ? 3 : 2;
    if (f & (IB | REL8)) i->imm = (int8_t)*p++;
    else if (f & IW) { uint16_t v; memcpy(&v, p, 2); p += 2; i->imm = v; }
    else if (f & (IZ | REL32)) { if ((f & IZ) && i->sz == 1) { int16_t v; memcpy(&v, p, 2); p += 2; i->imm = v; } else { int32_t v; memcpy(&v, p, 4); p += 4; i->imm = v; } }
    else if (b >= 0xb8 && b < 0xc0 && i->op < 0x100) { if (w) { memcpy(&i->imm, p, 8); p += 8; } else if (i->pre66) { uint16_t v; memcpy(&v, p, 2); p += 2; i->imm = v; } else { uint32_t v; memcpy(&v, p, 4); p += 4; i->imm = v; } }
    if (p - s > 15) return 0;
    /* forms jit_decode() can measure but step() has no meaning for */
    if ((i->op == 0xc6 || i->op == 0xc7 || i->op == 0x8f) && g) return 0;
    if (i->op == 0xfe && g > 1) return 0;
    if (i->op == 0xff && (g == 3 || g == 5 || g == 7)) return 0;
    if (i->op == 0x8d && !i->mem) return 0;
    if (i->op == 0x1ba && g < 4) return 0;
    if (i->op == 0x1c7 && (g != 1 || !i->mem)) return 0;
    if (((i->op >= 0xc0 && i->op <= 0xc1) || (i->op >= 0xd0 && i->op <= 0xd3)) && g == 6) return 0;
    if (i->lock && !i->mem) return 0;
    if (i->op == 0x9c || i->op == 0x9d) { if (i->pre66) return 0; }
    if ((i->op == 0x16f || i->op == 0x17f || i->op == 0x16e || i->op == 0x17e || i->op == 0x1ef || i->op == 0x1d6) && !i->pre66 && !i->rep) return 0;   /* MMX */
    { int o = i->op, x = i->rep ? i->rep : i->pre66 ? 0x66 : 0;                /* the prefixes each packed instruction comes with */
      if (((o >= 0x160 && o < 0x16e) || (o >= 0x171 && o < 0x177) || o == 0x1c4 || o == 0x1c5 || (o > 0x1d0 && o != 0x1e6 && o < 0x200)) && x != 0x66) return 0;
      if (o >= 0x171 && o < 0x174 && (i->mem || !(g == 2 || g == 6 || (g == 4 && o != 0x173) || ((g == 3 || g == 7) && o == 0x173)))) return 0;
      if ((o == 0x170 || o == 0x1e6) && !x) return 0;
      if ((o == 0x17c || o == 0x17d || o == 0x1d0) && x != 0x66 && x != 0xf2) return 0;
      if ((o == 0x113 || o == 0x117 || o == 0x12b || o == 0x1e7) && !i->mem) return 0;
      if ((o == 0x113 || o == 0x117 || o == 0x114 || o == 0x115 || o == 0x12b || o == 0x150 || o == 0x155 || o == 0x156 || o == 0x1c6) && i->rep) return 0;
      if ((o == 0x112 || o == 0x116) && ((x == 0x66 && !i->mem) || (x == 0xf2 && o == 0x116))) return 0;
      if ((o == 0x150 || o == 0x1c5) && i->mem) return 0;
      if ((o == 0x152 || o == 0x153) && (x == 0x66 || x == 0xf2)) return 0;
      if (o == 0x15b && x == 0xf2) return 0;
      if (o == 0x1b8 && x != 0xf3) return 0;
      if (o == 0x1c3 && (!i->mem || x)) return 0;
      if (o == 0x1ae && (x || (i->mem ? g != 2 && g != 3 : g < 5))) return 0; }
    if ((i->op == 0x128 || i->op == 0x129 || i->op == 0x157 || i->op == 0x154) && i->rep) return 0;
    if ((i->op == 0x12a || i->op == 0x12c || i->op == 0x12d) && !i->rep) return 0;
    i->len = (uint8_t)(p - s); i->next = pc + i->len;
    return 1;
}

/* ---------------------------------------------------------------- memory, in the order x86 promises */
static inline uint64_t ld(uint64_t a, int sz) {
    uint64_t v = 0; const void *p = (const void *)(uintptr_t)a;
    switch (sz) { case 0: v = *(volatile const uint8_t *)p; break; case 1: v = *(volatile const uint16_t *)p; break; case 2: v = *(volatile const uint32_t *)p; break; default: v = *(volatile const uint64_t *)p; }
    __asm__ volatile("dmb ishld" ::: "memory"); return v;
}
static inline void st(uint64_t a, int sz, uint64_t v) {
    void *p = (void *)(uintptr_t)a; __asm__ volatile("dmb ish" ::: "memory");
    switch (sz) { case 0: *(volatile uint8_t *)p = (uint8_t)v; break; case 1: *(volatile uint16_t *)p = (uint16_t)v; break; case 2: *(volatile uint32_t *)p = (uint32_t)v; break; default: *(volatile uint64_t *)p = v; }
}
static int cas(uint64_t a, int sz, uint64_t *old, uint64_t v) {
    void *p = (void *)(uintptr_t)a; int ok;
    switch (sz) {
    case 0: { uint8_t o = (uint8_t)*old; ok = __atomic_compare_exchange_n((uint8_t *)p, &o, (uint8_t)v, 0, 5, 5); *old = o; break; }
    case 1: { uint16_t o = (uint16_t)*old; ok = __atomic_compare_exchange_n((uint16_t *)p, &o, (uint16_t)v, 0, 5, 5); *old = o; break; }
    case 2: { uint32_t o = (uint32_t)*old; ok = __atomic_compare_exchange_n((uint32_t *)p, &o, (uint32_t)v, 0, 5, 5); *old = o; break; }
    default: ok = __atomic_compare_exchange_n((uint64_t *)p, old, v, 0, 5, 5);
    }
    return ok;
}
static inline uint64_t ea(const cpu_t *c, const ins *i) {
    uint64_t a = (uint64_t)i->disp;
    if (i->rip) a += i->next; if (i->base >= 0) a += c->r[i->base]; if (i->index >= 0) a += c->r[i->index] << i->scale;
    if (i->gs) a += c->fsbase;
    return a;
}
static inline uint64_t get(const cpu_t *c, const ins *i, int r, int sz) {
    if (!sz && !i->rex && r >= 4 && r < 8) return c->r[r - 4] >> 8 & 0xff;       /* ah ch dh bh */
    return c->r[r] & f_mask(sz);
}
static inline void set(cpu_t *c, const ins *i, int r, int sz, uint64_t v) {
    if (sz == 3) c->r[r] = v; else if (sz == 2) c->r[r] = (uint32_t)v;
    else if (sz == 1) c->r[r] = (c->r[r] & ~0xffffull) | (v & 0xffff);
    else if (!i->rex && r >= 4 && r < 8) c->r[r - 4] = (c->r[r - 4] & ~0xff00ull) | (v & 0xff) << 8;
    else c->r[r] = (c->r[r] & ~0xffull) | (v & 0xff);
}
static inline uint64_t rm(const cpu_t *c, const ins *i, int sz) { return i->mem ? ld(ea(c, i), sz) : get(c, i, i->rm, sz); }
static inline void wrm(cpu_t *c, const ins *i, int sz, uint64_t v) { if (i->mem) st(ea(c, i), sz, v); else set(c, i, i->rm, sz, v); }
static inline void flags(cpu_t *c, int kind, int sz, uint64_t res, uint64_t a, uint64_t b, uint32_t cf) { c->fop = FOP(kind, sz); c->fres = res; c->fa = a; c->fb = b; c->fcf = cf; }
static inline uint32_t cf(const cpu_t *c) { return f_cf(c->fop, c->fres, c->fa, c->fb, c->fcf); }
static inline uint32_t all(const cpu_t *c) { return f_all(c->fop, c->fres, c->fa, c->fb, c->fcf); }
static inline int cond(const cpu_t *c, int cc) { return f_cond(cc, c->fop, c->fres, c->fa, c->fb, c->fcf); }
static void raw(cpu_t *c, uint32_t fl) { flags(c, F_RAW, 2, fl & FL_ARITH, 0, 0, 0); }
static void push(cpu_t *c, uint64_t v) { st(c->r[4] - 8, 3, v); c->r[4] -= 8; }
static uint64_t pop(cpu_t *c) { uint64_t v = ld(c->r[4], 3); c->r[4] += 8; return v; }

/* add or adc sbb and sub xor cmp: the result; its flags in o */
typedef struct { int kind; uint64_t res, a, b; uint32_t cf; } fl_t;
static uint64_t alu(int op, uint64_t a, uint64_t b, uint32_t carry, fl_t *o) {
    static const uint8_t kind[8] = {F_ADD, F_LOGIC, F_ADC, F_SBB, F_LOGIC, F_SUB, F_LOGIC, F_SUB};
    uint64_t r = 0;
    switch (op) { case 0: r = a + b; break; case 1: r = a | b; break; case 2: r = a + b + carry; break; case 3: r = a - b - carry; break; case 4: r = a & b; break; case 6: r = a ^ b; break; default: r = a - b; }
    *o = (fl_t){kind[op], r, a, b, op == 2 || op == 3 ? carry : 0}; return r;
}
static void take(cpu_t *c, const fl_t *o, int sz) { flags(c, o->kind, sz, o->res, o->a, o->b, o->cf); }
/* a read, a change and a write of the r/m operand; one step for other threads when the program asks for that (lock) */
#define RMW(sz_, v_, expr) do { uint64_t v_; if (i->lock) { uint64_t A_ = ea(c, i); v_ = ld(A_, sz_); for (;;) { uint64_t n_ = (expr); if (cas(A_, sz_, &v_, n_)) break; } } \
                                else { v_ = rm(c, i, sz_); uint64_t n_ = (expr); wrm(c, i, sz_, n_); } } while (0)

static int shift(cpu_t *c, const ins *i, uint32_t n) {
    int sz = i->sz, g = i->reg & 7; uint32_t bits = 8u << sz; n &= sz == 3 ? 63 : 31;
    uint64_t a = rm(c, i, sz), r;
    if (!n) { if (sz == 2 && !i->mem) set(c, i, i->rm, sz, a); return 1; }   /* no flags, but a 32-bit register is still written */
    if (g == 2 || g == 3) {                      /* rcl, rcr: through the carry, a bit at a time */
        uint32_t old = all(c), cy = old & 1, of = 0; uint32_t k = n % (sz < 2 ? bits + 1 : 65); r = a;
        if (g == 3) of = ((r & f_msb(sz)) != 0) ^ cy;
        for (; k; k--) { uint32_t out; if (g == 2) { out = (r & f_msb(sz)) != 0; r = (r << 1 | cy) & f_mask(sz); } else { out = (uint32_t)(r & 1); r = r >> 1 | (cy ? f_msb(sz) : 0); } cy = out; }
        if (g == 2) of = ((r & f_msb(sz)) != 0) ^ cy;
        wrm(c, i, sz, r); raw(c, (old & ~(FL_CF | FL_OF)) | cy | of * FL_OF); return 1;
    }
    if (g < 2) {                                 /* rol, ror: carry and overflow only */
        uint32_t k = n % bits, old = all(c); r = a;
        if (k) r = g ? a >> k | a << (bits - k) : a << k | a >> (bits - k);
        r &= f_mask(sz); uint32_t top = (r & f_msb(sz)) != 0, cy = g ? top : (uint32_t)(r & 1), of = g ? top ^ ((r & f_msb(sz) >> 1) != 0) : top ^ cy;
        wrm(c, i, sz, r); raw(c, (old & ~(FL_CF | FL_OF)) | cy | of * FL_OF); return 1;
    }
    if (g == 5) { r = n < 64 ? a >> n : 0; wrm(c, i, sz, r); flags(c, F_SHR, sz, r, a, n, 0); }
    else if (g == 7) { r = (uint64_t)(f_sext(a, sz) >> n); wrm(c, i, sz, r); flags(c, F_SAR, sz, r, a, n, 0); }
    else { r = a << n; wrm(c, i, sz, r); flags(c, F_SHL, sz, r, a, n, 0); }
    return 1;
}
static int muldiv(cpu_t *c, const ins *i) {      /* f6/f7 /4 to /7 */
    int sz = i->sz, g = i->reg & 7; uint64_t b = rm(c, i, sz); uint32_t bits = 8u << sz;
    if (g < 6) {
        uint64_t a = c->r[0] & f_mask(sz); unsigned __int128 p = g == 4 ? (unsigned __int128)a * b : (unsigned __int128)((__int128)f_sext(a, sz) * f_sext(b, sz));
        uint64_t lo = (uint64_t)p & f_mask(sz), hi = (uint64_t)(p >> bits) & f_mask(sz); int over = g == 4 ? hi != 0 : (__int128)p != f_sext(lo, sz);
        if (!sz) set(c, i, 0, 1, (uint64_t)p); else { set(c, i, 0, sz, lo); set(c, i, 2, sz, hi); }
        flags(c, F_MUL, sz, lo, 0, (uint64_t)over, 0); return 1;
    }
    if (!b) return 0;
    unsigned __int128 n = sz ? (unsigned __int128)(c->r[2] & f_mask(sz)) << bits | (c->r[0] & f_mask(sz)) : c->r[0] & 0xffff; uint64_t q, r;
    if (g == 6) { if ((n / b) >> bits) return 0; q = (uint64_t)(n / b); r = (uint64_t)(n % b); }
    else {
        __int128 s = sz == 3 ? (__int128)n : sz == 0 ? (int16_t)n : (__int128)((int64_t)((uint64_t)n << (64 - 2 * bits)) >> (64 - 2 * bits)), d = f_sext(b, sz);
        if (d == -1 && sz == 3 && s == (__int128)1 << 127) return 0;
        __int128 t = s / d; if (t != f_sext((uint64_t)t, sz)) return 0;
        q = (uint64_t)t; r = (uint64_t)(s % d);
    }
    if (!sz) c->r[0] = (c->r[0] & ~0xffffull) | (q & 0xff) | (r & 0xff) << 8; else { set(c, i, 0, sz, q); set(c, i, 2, sz, r); }
    return 1;
}
static int strings(cpu_t *c, const ins *i) {     /* movs, stos */
    int sz = i->sz; uint64_t n = i->rep ? c->r[1] : 1; int64_t d = c->df ? -(1 << sz) : 1 << sz; int mv = i->op < 0xa8;
    for (; n; n--) { st(c->r[7], sz, mv ? ld(c->r[6], sz) : c->r[0]); if (mv) c->r[6] += (uint64_t)d; c->r[7] += (uint64_t)d; if (i->rep) c->r[1]--; }
    return 1;
}
static int scans(cpu_t *c, const ins *i) {       /* cmps, lods, scas */
    int sz = i->sz, w = i->op & 0xfe; int64_t d = c->df ? -(1 << sz) : 1 << sz;
    if (i->rep && !c->r[1]) return 1;
    for (;;) {
        uint64_t a = w == 0xae ? c->r[0] & f_mask(sz) : ld(c->r[6], sz), b = 0;
        if (w == 0xac) set(c, i, 0, sz, a); else b = ld(c->r[7], sz);
        if (w != 0xae) c->r[6] += (uint64_t)d; if (w != 0xac) { c->r[7] += (uint64_t)d; flags(c, F_SUB, sz, a - b, a, b, 0); }
        if (!i->rep || !--c->r[1] || (w != 0xac && (a == b) != (i->rep == 0xf3))) return 1;
    }
}
static void bits_op(cpu_t *c, const ins *i, int what, uint64_t n, int by_reg) {   /* bt bts btr btc */
    int sz = i->sz; uint32_t w = 8u << sz, old = all(c); uint64_t bit = 1ull << (n & (w - 1)), v;
    if (i->mem) {
        uint64_t a = ea(c, i) + (by_reg ? (uint64_t)((f_sext(n, sz) >> (3 + sz)) << sz) : 0);
        v = ld(a, sz);
        if (what) for (;;) { uint64_t x = what == 1 ? v | bit : what == 2 ? v & ~bit : v ^ bit; if (!i->lock) { st(a, sz, x); break; } if (cas(a, sz, &v, x)) break; }
    } else { v = get(c, i, i->rm, sz); if (what) set(c, i, i->rm, sz, what == 1 ? v | bit : what == 2 ? v & ~bit : v ^ bit); }
    raw(c, (old & ~FL_CF) | ((v & bit) != 0));
}
/* SSE: moves, and the arithmetic of one number or of a whole register. The program's AFP mode is on (a64_next) */
static int sse(cpu_t *c, const ins *i) {
    int op = i->op & 0xff, k = i->rep == 0xf3 ? 1 : i->rep == 0xf2 ? 2 : i->pre66 ? 3 : 0;   /* ss sd pd ps */
    xmm_t *d = &c->x[i->reg], s; uint64_t a = i->mem ? ea(c, i) : 0;
#define SRC(n) do { memset(&s, 0, 16); if (!i->mem) s = c->x[i->rm]; else if ((n) == 16) { s.q[0] = ld(a, 3); s.q[1] = ld(a + 8, 3); } else s.q[0] = ld(a, (n) == 8 ? 3 : 2); } while (0)
#define DST(n) do { if (!i->mem) { if ((n) == 16) c->x[i->rm] = *d; else if ((n) == 8) c->x[i->rm].q[0] = d->q[0]; else c->x[i->rm].d[0] = d->d[0]; } \
                    else if ((n) == 16) { st(a, 3, d->q[0]); st(a + 8, 3, d->q[1]); } else st(a, (n) == 8 ? 3 : 2, d->q[0]); } while (0)
    int n = k == 1 ? 4 : k == 2 ? 8 : 16;
    switch (op) {
    case 0x10: SRC(n); if (n == 16 || i->mem) *d = s; else if (n == 8) d->q[0] = s.q[0]; else d->d[0] = s.d[0]; return 1;
    case 0x11: DST(n); return 1;
    case 0x28: case 0x6f: SRC(16); *d = s; return 1;
    case 0x29: case 0x7f: DST(16); return 1;
    case 0x6e: { uint64_t v = rm(c, i, i->rex & 8 ? 3 : 2); d->q[0] = v; d->q[1] = 0; return 1; }
    case 0x7e: if (k == 1) { SRC(8); d->q[0] = s.q[0]; d->q[1] = 0; } else wrm(c, i, i->rex & 8 ? 3 : 2, d->q[0]); return 1;
    case 0xd6: if (i->mem) st(a, 3, d->q[0]); else { c->x[i->rm].q[0] = d->q[0]; c->x[i->rm].q[1] = 0; } return 1;
    case 0x57: case 0xef: SRC(16); d->q[0] ^= s.q[0]; d->q[1] ^= s.q[1]; return 1;
    case 0x54: SRC(16); d->q[0] &= s.q[0]; d->q[1] &= s.q[1]; return 1;
    case 0x51: case 0x58: case 0x59: case 0x5c: case 0x5e: {
        SRC(n); int dbl = k > 1, cnt = k == 1 || k == 2 ? 1 : dbl ? 2 : 4;
        for (int e = 0; e < cnt; e++) {
            if (dbl) { double x = d->g[e], y = s.g[e]; d->g[e] = op == 0x51 ? sse_sqrt(y) : op == 0x58 ? sse_add(x, y) : op == 0x59 ? sse_mul(x, y) : op == 0x5c ? sse_sub(x, y) : sse_div(x, y); }
            else { float x = d->f[e], y = s.f[e]; d->f[e] = op == 0x51 ? sse_sqrtf(y) : op == 0x58 ? sse_addf(x, y) : op == 0x59 ? sse_mulf(x, y) : op == 0x5c ? sse_subf(x, y) : sse_divf(x, y); }
        } return 1; }
    case 0x5a: if (k == 1) { SRC(4); d->g[0] = s.f[0]; } else if (k == 2) { SRC(8); d->f[0] = (float)s.g[0]; } else return 0; return 1;
    case 0x2a: { int w = i->rex & 8 ? 3 : 2; int64_t v = f_sext(rm(c, i, w), w); if (k == 1) d->f[0] = (float)v; else d->g[0] = (double)v; return 1; }
    case 0x2c: case 0x2d: {
        SRC(k == 1 ? 4 : 8); double v = k == 1 ? s.f[0] : s.g[0];
        c->r[i->reg] = i->rex & 8 ? (uint64_t)cvt_i64_(v, op == 0x2c, c->mxcsr) : (uint32_t)cvt_i32_(v, op == 0x2c, c->mxcsr); return 1; }
    case 0x2e: case 0x2f: { if (k == 1 || k == 2) return 0; int dbl = k == 3; SRC(dbl ? 8 : 4); double x = dbl ? d->g[0] : d->f[0], y = dbl ? s.g[0] : s.f[0];
        raw(c, isnan(x) || isnan(y) ? FL_ZF | FL_PF | FL_CF : x < y ? FL_CF : x == y ? FL_ZF : 0); return 1; }
    }
    return 0;
}
/* each lane of the answer from the lanes a (destination) and b (source) */
#define LANES(n, F, T, expr) do { for (int e = 0; e < (n); e++) { T a = (T)d->F[e], b = (T)s.F[e]; (void)a; r.F[e] = (__typeof__(r.F[0]))(expr); } } while (0)
static int holds(int p, double a, double b) { int un = isnan(a) || isnan(b), y = (p & 3) == 0 ? a == b : (p & 3) == 1 ? a < b : (p & 3) == 2 ? a <= b : un; return p & 4 ? !y : y; }   /* cmpps and its kind */
/* the packed instructions of 0f: whole numbers, shuffles, comparisons and conversions */
static int packed(cpu_t *c, const ins *i) {
    int op = i->op & 0xff, k = i->rep == 0xf3 ? 1 : i->rep == 0xf2 ? 2 : i->pre66 ? 3 : 0, im = (int)(i->imm & 0xff), g = i->reg & 7; uint64_t a = i->mem ? ea(c, i) : 0;
    xmm_t *d = &c->x[i->reg], s, r;
    switch (op) {                                /* those that do not read 16 bytes */
    case 0x12: if (k == 1 || (k == 2 && !i->mem)) break; if (k == 2) { d->q[0] = d->q[1] = ld(a, 3); return 1; } d->q[0] = i->mem ? ld(a, 3) : c->x[i->rm].q[1]; return 1;
    case 0x16: if (k == 1) break; d->q[1] = i->mem ? ld(a, 3) : c->x[i->rm].q[0]; return 1;
    case 0x13: st(a, 3, d->q[0]); return 1; case 0x17: st(a, 3, d->q[1]); return 1;
    case 0x2b: case 0xe7: st(a, 3, d->q[0]); st(a + 8, 3, d->q[1]); return 1;
    case 0xc4: d->w[im & 7] = (uint16_t)rm(c, i, i->mem ? 1 : 2); return 1;
    case 0xc5: c->r[i->reg] = c->x[i->rm].w[im & 7]; return 1;
    case 0x71: case 0x72: case 0x73: {
        d = &c->x[i->rm]; r = *d; int w = op == 0x71 ? 16 : op == 0x72 ? 32 : 64;
        if (op == 0x73 && (g & 3) == 3) { memset(&r, 0, 16); if (im < 16) { if (g == 3) memcpy(r.b, d->b + im, 16 - (size_t)im); else memcpy(r.b + im, d->b, 16 - (size_t)im); } *d = r; return 1; }
        if (im >= w) { if (g != 4) { memset(d, 0, 16); return 1; } im = w - 1; }
        for (int e = 0; e < 128 / w; e++) if (w == 16) r.w[e] = (uint16_t)(g == 2 ? d->w[e] >> im : g == 4 ? d->sw[e] >> im : d->w[e] << im); else if (w == 32) r.d[e] = g == 2 ? d->d[e] >> im : g == 4 ? (uint32_t)(d->sd[e] >> im) : d->d[e] << im; else r.q[e] = g == 2 ? d->q[e] >> im : d->q[e] << im;
        *d = r; return 1; }
    }
    int n = op == 0x52 || op == 0x53 || op == 0x5d || op == 0x5f || op == 0xc2 ? k == 1 ? 4 : k == 2 ? 8 : 16 : (op == 0x5a && !k) || (op == 0xe6 && k == 1) ? 8 : 16;
    SRC(n); r = *d;
    switch (op) {
    case 0x12: if (k == 2) r.q[0] = r.q[1] = s.q[0]; else { r.d[0] = r.d[1] = s.d[0]; r.d[2] = r.d[3] = s.d[2]; } break;
    case 0x16: r.d[0] = r.d[1] = s.d[1]; r.d[2] = r.d[3] = s.d[3]; break;
    case 0x14: if (k) r.q[1] = s.q[0]; else { r.d[0] = d->d[0]; r.d[1] = s.d[0]; r.d[2] = d->d[1]; r.d[3] = s.d[1]; } break;
    case 0x15: if (k) { r.q[0] = d->q[1]; r.q[1] = s.q[1]; } else { r.d[0] = d->d[2]; r.d[1] = s.d[2]; r.d[2] = d->d[3]; r.d[3] = s.d[3]; } break;
    case 0x50: { uint32_t v = 0; if (k) v = (uint32_t)(s.q[0] >> 63 | s.q[1] >> 63 << 1); else for (int e = 0; e < 4; e++) v |= (s.d[e] >> 31) << e; c->r[i->reg] = v; return 1; }
    case 0x52: for (int e = 0; e < n / 4; e++) r.f[e] = sse_rsqrt(s.f[e]); break; case 0x53: for (int e = 0; e < n / 4; e++) r.f[e] = sse_rcp(s.f[e]); break;
    case 0x55: case 0xdf: LANES(2, q, uint64_t, ~a & b); break; case 0x56: case 0xeb: LANES(2, q, uint64_t, a | b); break; case 0xdb: LANES(2, q, uint64_t, a & b); break;
    case 0x5a: if (k == 3) { r.f[0] = (float)s.g[0]; r.f[1] = (float)s.g[1]; r.q[1] = 0; } else { r.g[0] = s.f[0]; r.g[1] = s.f[1]; } break;
    case 0x5b: for (int e = 0; e < 4; e++) if (!k) r.f[e] = (float)s.sd[e]; else r.sd[e] = cvt_i32_(s.f[e], k == 1, c->mxcsr); break;
    case 0xe6: if (k == 1) { r.g[0] = s.sd[0]; r.g[1] = s.sd[1]; } else { r.sd[0] = cvt_i32_(s.g[0], k == 3, c->mxcsr); r.sd[1] = cvt_i32_(s.g[1], k == 3, c->mxcsr); r.q[1] = 0; } break;
    case 0x5d: case 0x5f: case 0xc2:
        if (k > 1) for (int e = 0; e < n / 8; e++) { double x = d->g[e], y = s.g[e]; if (op == 0xc2) r.q[e] = holds(im & 7, x, y) ? ~0ull : 0; else r.q[e] = (op == 0x5d ? x < y : x > y) ? d->q[e] : s.q[e]; }
        else for (int e = 0; e < n / 4; e++) { float x = d->f[e], y = s.f[e]; if (op == 0xc2) r.d[e] = holds(im & 7, x, y) ? ~0u : 0; else r.d[e] = (op == 0x5d ? x < y : x > y) ? d->d[e] : s.d[e]; }
        break;
    case 0xc6: if (k) { r.q[0] = d->q[im & 1]; r.q[1] = s.q[im >> 1 & 1]; } else for (int e = 0; e < 4; e++) r.d[e] = (e < 2 ? d : &s)->d[im >> 2 * e & 3]; break;
    case 0x7c: case 0x7d: if (k == 3) { r.g[0] = op == 0x7c ? sse_add(d->g[0], d->g[1]) : sse_sub(d->g[0], d->g[1]); r.g[1] = op == 0x7c ? sse_add(s.g[0], s.g[1]) : sse_sub(s.g[0], s.g[1]); }
        else for (int e = 0; e < 4; e++) { const xmm_t *q = e < 2 ? d : &s; float x = q->f[e * 2 & 3], y = q->f[(e * 2 & 3) + 1]; r.f[e] = op == 0x7c ? sse_addf(x, y) : sse_subf(x, y); } break;
    case 0xd0: if (k == 3) { r.g[0] = sse_sub(d->g[0], s.g[0]); r.g[1] = sse_add(d->g[1], s.g[1]); } else for (int e = 0; e < 4; e++) r.f[e] = e & 1 ? sse_addf(d->f[e], s.f[e]) : sse_subf(d->f[e], s.f[e]); break;
    case 0x70: if (k == 3) for (int e = 0; e < 4; e++) r.d[e] = s.d[im >> 2 * e & 3]; else { int h = k == 1 ? 4 : 0; r = s; for (int e = 0; e < 4; e++) r.w[h + e] = s.w[h + (im >> 2 * e & 3)]; } break;
    case 0x60: case 0x68: for (int e = 0; e < 8; e++) r.b[2 * e] = d->b[e + op - 0x60], r.b[2 * e + 1] = s.b[e + op - 0x60]; break;
    case 0x61: case 0x69: { int h = op == 0x69 ? 4 : 0; for (int e = 0; e < 4; e++) r.w[2 * e] = d->w[e + h], r.w[2 * e + 1] = s.w[e + h]; break; }
    case 0x62: case 0x6a: { int h = op == 0x6a ? 2 : 0; for (int e = 0; e < 2; e++) r.d[2 * e] = d->d[e + h], r.d[2 * e + 1] = s.d[e + h]; break; }
    case 0x6c: r.q[1] = s.q[0]; break; case 0x6d: r.q[0] = d->q[1]; r.q[1] = s.q[1]; break;
    case 0x63: for (int e = 0; e < 8; e++) r.sb[e] = sat_s8(d->sw[e]), r.sb[e + 8] = sat_s8(s.sw[e]); break; case 0x67: for (int e = 0; e < 8; e++) r.b[e] = sat_u8(d->sw[e]), r.b[e + 8] = sat_u8(s.sw[e]); break;
    case 0x6b: for (int e = 0; e < 4; e++) r.sw[e] = sat_s16(d->sd[e]), r.sw[e + 4] = sat_s16(s.sd[e]); break;
    case 0x64: LANES(16, sb, int, a > b ? -1 : 0); break; case 0x65: LANES(8, sw, int, a > b ? -1 : 0); break; case 0x66: LANES(4, sd, int, a > b ? -1 : 0); break;
    case 0x74: LANES(16, b, int, a == b ? -1 : 0); break; case 0x75: LANES(8, w, int, a == b ? -1 : 0); break; case 0x76: LANES(4, d, uint32_t, a == b ? ~0u : 0); break;
    case 0xd1: case 0xd2: case 0xd3: case 0xe1: case 0xe2: case 0xf1: case 0xf2: case 0xf3: {
        int w = 8 << (op & 3), left = op > 0xf0, sign = op >= 0xe0 && !left; uint64_t t = s.q[0]; if (t >= (uint64_t)w) { if (!sign) { memset(&r, 0, 16); break; } t = (uint64_t)w - 1; }
        if (w == 16) for (int e = 0; e < 8; e++) r.w[e] = (uint16_t)(left ? d->w[e] << t : sign ? d->sw[e] >> t : d->w[e] >> t);
        else if (w == 32) for (int e = 0; e < 4; e++) r.d[e] = left ? d->d[e] << t : sign ? (uint32_t)(d->sd[e] >> t) : d->d[e] >> t; else for (int e = 0; e < 2; e++) r.q[e] = left ? d->q[e] << t : d->q[e] >> t; break; }
    case 0xd4: LANES(2, q, uint64_t, a + b); break; case 0xfb: LANES(2, q, uint64_t, a - b); break;
    case 0xd5: LANES(8, sw, int, a * b); break; case 0xe5: LANES(8, sw, int, a * b >> 16); break; case 0xe4: LANES(8, w, uint32_t, a * b >> 16); break;
    case 0xd7: { uint32_t v = 0; for (int e = 0; e < 16; e++) v |= (uint32_t)(s.b[e] >> 7) << e; c->r[i->reg] = v; return 1; }
    case 0xd8: LANES(16, b, int, sat_u8(a - b)); break; case 0xd9: LANES(8, w, int, sat_u16(a - b)); break; case 0xdc: LANES(16, b, int, sat_u8(a + b)); break; case 0xdd: LANES(8, w, int, sat_u16(a + b)); break;
    case 0xe8: LANES(16, sb, int, sat_s8(a - b)); break; case 0xe9: LANES(8, sw, int, sat_s16(a - b)); break; case 0xec: LANES(16, sb, int, sat_s8(a + b)); break; case 0xed: LANES(8, sw, int, sat_s16(a + b)); break;
    case 0xda: LANES(16, b, int, a < b ? a : b); break; case 0xde: LANES(16, b, int, a > b ? a : b); break; case 0xea: LANES(8, sw, int, a < b ? a : b); break; case 0xee: LANES(8, sw, int, a > b ? a : b); break;
    case 0xe0: LANES(16, b, int, (a + b + 1) >> 1); break; case 0xe3: LANES(8, w, int, (a + b + 1) >> 1); break;
    case 0xf4: r.q[0] = (uint64_t)d->d[0] * s.d[0]; r.q[1] = (uint64_t)d->d[2] * s.d[2]; break;
    case 0xf5: for (int e = 0; e < 4; e++) r.d[e] = (uint32_t)(d->sw[2 * e] * s.sw[2 * e]) + (uint32_t)(d->sw[2 * e + 1] * s.sw[2 * e + 1]); break;
    case 0xf6: for (int h = 0; h < 2; h++) { uint32_t v = 0; for (int e = 0; e < 8; e++) v += (uint32_t)abs(d->b[8 * h + e] - s.b[8 * h + e]); r.q[h] = v; } break;
    case 0xf8: LANES(16, b, int, a - b); break; case 0xf9: LANES(8, w, int, a - b); break; case 0xfa: LANES(4, d, uint32_t, a - b); break;
    case 0xfc: LANES(16, b, int, a + b); break; case 0xfd: LANES(8, w, int, a + b); break; case 0xfe: LANES(4, d, uint32_t, a + b); break;
    default: return 0;
    }
    *d = r; return 1;
}
/* 0f 38 and 0f 3a: SSSE3 and SSE4.1 */
static int sse4(cpu_t *c, const ins *i) {
    int op = i->op, im = (int)(i->imm & 0xff); uint64_t a = i->mem ? ea(c, i) : 0; xmm_t *d = &c->x[i->reg], s, r = *d;
    switch (op) {                                /* a lane to or from memory or a register */
    case 0x314: case 0x315: { uint64_t v = op == 0x314 ? d->b[im & 15] : d->w[im & 7]; if (i->mem) st(a, op - 0x314, v); else c->r[i->rm] = v; return 1; }
    case 0x316: if (i->rex & 8) wrm(c, i, 3, d->q[im & 1]); else wrm(c, i, 2, d->d[im & 3]); return 1; case 0x317: wrm(c, i, 2, d->d[im & 3]); return 1;
    case 0x320: d->b[im & 15] = (uint8_t)(i->mem ? ld(a, 0) : c->r[i->rm]); return 1;
    case 0x321: { uint32_t v = i->mem ? (uint32_t)ld(a, 2) : c->x[i->rm].d[im >> 6]; d->d[im >> 4 & 3] = v; for (int e = 0; e < 4; e++) if (im >> e & 1) d->d[e] = 0; return 1; }
    case 0x322: if (i->rex & 8) d->q[im & 1] = rm(c, i, 3); else d->d[im & 3] = (uint32_t)rm(c, i, 2); return 1;
    }
    if ((op & 0xfe8) == 0x220 && (op & 7) < 6) { static const uint8_t w[] = {3, 2, 1, 3, 2, 3}; memset(&s, 0, 16); s.q[0] = i->mem ? ld(a, w[op & 7]) : c->x[i->rm].q[0]; }
    else if ((op & 0xff8) == 0x230 && (op & 7) < 6) { static const uint8_t w[] = {3, 2, 1, 3, 2, 3}; memset(&s, 0, 16); s.q[0] = i->mem ? ld(a, w[op & 7]) : c->x[i->rm].q[0]; }
    else if (op == 0x30a) SRC(4); else if (op == 0x30b) SRC(8); else SRC(16);
    switch (op) {
    case 0x200: for (int e = 0; e < 16; e++) r.b[e] = s.b[e] & 0x80 ? 0 : d->b[s.b[e] & 15]; break;
    case 0x201: case 0x205: for (int e = 0; e < 8; e++) { const xmm_t *q = e < 4 ? d : &s; int x = q->sw[e * 2 & 7], y = q->sw[(e * 2 & 7) + 1]; r.sw[e] = (int16_t)(op == 0x201 ? x + y : x - y); } break;
    case 0x202: case 0x206: for (int e = 0; e < 4; e++) { const xmm_t *q = e < 2 ? d : &s; uint32_t x = q->d[e * 2 & 3], y = q->d[(e * 2 & 3) + 1]; r.d[e] = op == 0x202 ? x + y : x - y; } break;
    case 0x204: for (int e = 0; e < 8; e++) r.sw[e] = sat_s16(d->b[2 * e] * s.sb[2 * e] + d->b[2 * e + 1] * s.sb[2 * e + 1]); break;
    case 0x20b: LANES(8, sw, int, ((a * b >> 14) + 1) >> 1); break;
    case 0x210: for (int e = 0; e < 16; e++) if (c->x[0].b[e] & 0x80) r.b[e] = s.b[e]; break; case 0x214: for (int e = 0; e < 4; e++) if (c->x[0].d[e] >> 31) r.d[e] = s.d[e]; break; case 0x215: for (int e = 0; e < 2; e++) if (c->x[0].q[e] >> 63) r.q[e] = s.q[e]; break;
    case 0x217: raw(c, (((d->q[0] & s.q[0]) | (d->q[1] & s.q[1])) ? 0 : FL_ZF) | (((~d->q[0] & s.q[0]) | (~d->q[1] & s.q[1])) ? 0 : FL_CF)); return 1;
    case 0x21c: LANES(16, sb, int, b < 0 ? -b : b); break; case 0x21d: LANES(8, sw, int, b < 0 ? -b : b); break; case 0x21e: LANES(4, sd, int64_t, b < 0 ? -b : b); break;
#define WIDEN(n, F, G) for (int e = 0; e < (n); e++) r.F[e] = s.G[e]; break
    case 0x220: WIDEN(8, sw, sb); case 0x221: WIDEN(4, sd, sb); case 0x222: WIDEN(2, sq, sb); case 0x223: WIDEN(4, sd, sw); case 0x224: WIDEN(2, sq, sw); case 0x225: WIDEN(2, sq, sd);
    case 0x230: WIDEN(8, w, b); case 0x231: WIDEN(4, d, b); case 0x232: WIDEN(2, q, b); case 0x233: WIDEN(4, d, w); case 0x234: WIDEN(2, q, w); case 0x235: WIDEN(2, q, d);
    case 0x228: r.sq[0] = (int64_t)d->sd[0] * s.sd[0]; r.sq[1] = (int64_t)d->sd[2] * s.sd[2]; break; case 0x229: LANES(2, q, uint64_t, a == b ? ~0ull : 0); break; case 0x237: LANES(2, sq, int64_t, a > b ? -1 : 0); break;
    case 0x22a: if (!i->mem) return 0; r = s; break;
    case 0x22b: for (int e = 0; e < 4; e++) r.w[e] = sat_u16(d->sd[e]), r.w[e + 4] = sat_u16(s.sd[e]); break;
    case 0x238: LANES(16, sb, int, a < b ? a : b); break; case 0x23c: LANES(16, sb, int, a > b ? a : b); break; case 0x23a: LANES(8, w, int, a < b ? a : b); break; case 0x23e: LANES(8, w, int, a > b ? a : b); break;
    case 0x239: LANES(4, sd, int, a < b ? a : b); break; case 0x23d: LANES(4, sd, int, a > b ? a : b); break; case 0x23b: LANES(4, d, uint32_t, a < b ? a : b); break; case 0x23f: LANES(4, d, uint32_t, a > b ? a : b); break;
    case 0x240: LANES(4, d, uint32_t, a * b); break;
    case 0x308: for (int e = 0; e < 4; e++) r.f[e] = sse_roundf(s.f[e], im, c->mxcsr); break; case 0x309: for (int e = 0; e < 2; e++) r.g[e] = sse_roundd(s.g[e], im, c->mxcsr); break;
    case 0x30a: r.f[0] = sse_roundf(s.f[0], im, c->mxcsr); break; case 0x30b: r.g[0] = sse_roundd(s.g[0], im, c->mxcsr); break;
    case 0x30c: for (int e = 0; e < 4; e++) if (im >> e & 1) r.d[e] = s.d[e]; break; case 0x30d: for (int e = 0; e < 2; e++) if (im >> e & 1) r.q[e] = s.q[e]; break; case 0x30e: for (int e = 0; e < 8; e++) if (im >> e & 1) r.w[e] = s.w[e]; break;
    case 0x30f: { uint8_t t[48] = {0}; memcpy(t, s.b, 16); memcpy(t + 16, d->b, 16); if (im < 32) memcpy(r.b, t + im, 16); else memset(&r, 0, 16); break; }
    case 0x340: { float t[4]; for (int e = 0; e < 4; e++) t[e] = im >> (4 + e) & 1 ? sse_mulf(d->f[e], s.f[e]) : 0; float v = sse_addf(sse_addf(t[0], t[1]), sse_addf(t[2], t[3])); for (int e = 0; e < 4; e++) r.f[e] = im >> e & 1 ? v : 0; break; }
    default: return 0;
    }
    *d = r; return 1;
}
/* the instruction at i->pc, with c->eip left at what comes after it. 0: it has no answer here (a division error) */
static int step(cpu_t *c, const ins *i) {
    int op = i->op, sz = i->sz, g = i->reg & 7; fl_t f; c->eip = i->next;
    if (op < 0x40) {
        int k = op >> 3, how = op & 7; uint32_t cy = k == 2 || k == 3 ? cf(c) : 0;
        if (how < 2) { uint64_t b = get(c, i, i->reg, sz); if (k == 7) alu(k, rm(c, i, sz), b, 0, &f); else RMW(sz, v, alu(k, v, b, cy, &f)); }
        else if (how < 4) { uint64_t r = alu(k, get(c, i, i->reg, sz), rm(c, i, sz), cy, &f); if (k != 7) set(c, i, i->reg, sz, r); }
        else { uint64_t r = alu(k, c->r[0] & f_mask(sz), (uint64_t)i->imm, cy, &f); if (k != 7) set(c, i, 0, sz, r); }
        take(c, &f, sz); return 1;
    }
    int lowr = (op & 7) | (i->rex & 1) << 3;
    if (op >= 0x50 && op < 0x58) { push(c, c->r[lowr]); return 1; }
    if (op >= 0x58 && op < 0x60) { uint64_t v = pop(c); c->r[lowr] = v; return 1; }
    if ((op >= 0x70 && op < 0x80) || (op >= 0x180 && op < 0x190)) { if (cond(c, op & 15)) c->eip += (uint64_t)i->imm; return 1; }
    if (op >= 0xb0 && op < 0xc0) { set(c, i, lowr, sz, (uint64_t)i->imm); return 1; }
    if (op >= 0x140 && op < 0x150) { uint64_t v = rm(c, i, sz); if (!cond(c, op & 15)) v = get(c, i, i->reg, sz); set(c, i, i->reg, sz, v); return 1; }
    if (op >= 0x190 && op < 0x1a0) { wrm(c, i, 0, (uint64_t)cond(c, op & 15)); return 1; }
    if (op >= 0x1c8 && op < 0x1d0) { c->r[lowr] = sz == 3 ? __builtin_bswap64(c->r[lowr]) : __builtin_bswap32((uint32_t)c->r[lowr]); return 1; }
    if (op > 0x90 && op < 0x98) { uint64_t v = get(c, i, lowr, sz); set(c, i, lowr, sz, c->r[0]); set(c, i, 0, sz, v); return 1; }
    switch (op) {
    case 0x63: set(c, i, i->reg, sz, (uint64_t)f_sext(rm(c, i, 2), 2)); return 1;
    case 0x68: case 0x6a: push(c, (uint64_t)i->imm); return 1;
    case 0x69: case 0x6b: case 0x1af: {
        int64_t a = f_sext(op == 0x1af ? get(c, i, i->reg, sz) : rm(c, i, sz), sz), b = op == 0x1af ? f_sext(rm(c, i, sz), sz) : i->imm; __int128 p = (__int128)a * b;
        set(c, i, i->reg, sz, (uint64_t)p); flags(c, F_MUL, sz, (uint64_t)p, 0, p != f_sext((uint64_t)p, sz), 0); return 1; }
    case 0x80: case 0x81: case 0x83: { uint32_t cy = g == 2 || g == 3 ? cf(c) : 0; if (g == 7) alu(g, rm(c, i, sz), (uint64_t)i->imm, 0, &f); else RMW(sz, v, alu(g, v, (uint64_t)i->imm, cy, &f)); take(c, &f, sz); return 1; }
    case 0x84: case 0x85: alu(4, rm(c, i, sz), get(c, i, i->reg, sz), 0, &f); take(c, &f, sz); return 1;
    case 0xa8: case 0xa9: alu(4, c->r[0], (uint64_t)i->imm, 0, &f); take(c, &f, sz); return 1;
    case 0x86: case 0x87: { uint64_t n = get(c, i, i->reg, sz), v; if (i->mem) { uint64_t a = ea(c, i); v = ld(a, sz); while (!cas(a, sz, &v, n)) ; } else { v = get(c, i, i->rm, sz); set(c, i, i->rm, sz, n); } set(c, i, i->reg, sz, v); return 1; }
    case 0x88: case 0x89: wrm(c, i, sz, get(c, i, i->reg, sz)); return 1;
    case 0x8a: case 0x8b: set(c, i, i->reg, sz, rm(c, i, sz)); return 1;
    case 0x8d: { ins j = *i; j.gs = 0; set(c, i, i->reg, sz, ea(c, &j)); return 1; }
    case 0x8f: { uint64_t v = pop(c); wrm(c, i, 3, v); return 1; }
    case 0x90: case 0x11f: case 0x118: case 0x10d: return 1;
    case 0x98: set(c, i, 0, sz, (uint64_t)f_sext(c->r[0], sz - 1)); return 1;
    case 0x99: set(c, i, 2, sz, f_sext(c->r[0], sz) < 0 ? ~0ull : 0); return 1;
    case 0x9c: push(c, all(c) | 0x202 | c->df << 10 | c->idf); return 1;
    case 0x9d: { uint64_t v = pop(c); raw(c, (uint32_t)v); c->df = v >> 10 & 1; c->idf = v & 0x200000; return 1; }
    case 0xa4: case 0xa5: case 0xaa: case 0xab: return strings(c, i);
    case 0xa6: case 0xa7: case 0xac: case 0xad: case 0xae: case 0xaf: return scans(c, i);
    case 0xcc: case 0x10b: return 0;
    case 0x1ae: if (g == 2) c->mxcsr = (uint32_t)rm(c, i, 2); else if (g == 3) wrm(c, i, 2, c->mxcsr); else __asm__ volatile("dmb ish" ::: "memory"); return 1;
    case 0x1b8: { uint64_t v = rm(c, i, sz); set(c, i, i->reg, sz, (uint64_t)__builtin_popcountll(v)); raw(c, v ? 0 : FL_ZF); return 1; }
    case 0x1c3: wrm(c, i, sz, c->r[i->reg]); return 1;
    case 0xc0: case 0xc1: return shift(c, i, (uint32_t)i->imm); case 0xd0: case 0xd1: return shift(c, i, 1); case 0xd2: case 0xd3: return shift(c, i, (uint32_t)c->r[1]);
    case 0xc2: case 0xc3: { uint64_t to = pop(c); c->r[4] += (uint64_t)i->imm; c->eip = to; return 1; }
    case 0xc6: case 0xc7: wrm(c, i, sz, (uint64_t)i->imm); return 1;
    case 0xc9: c->r[4] = c->r[5]; { uint64_t v = pop(c); c->r[5] = v; } return 1;
    case 0xe8: push(c, i->next); c->eip = i->next + (uint64_t)i->imm; return 1;
    case 0xe9: case 0xeb: c->eip += (uint64_t)i->imm; return 1;
    case 0xf5: raw(c, all(c) ^ FL_CF); return 1; case 0xf8: raw(c, all(c) & ~FL_CF); return 1; case 0xf9: raw(c, all(c) | FL_CF); return 1;
    case 0xfc: c->df = 0; return 1; case 0xfd: c->df = 1; return 1;
    case 0xf6: case 0xf7:
        if (g < 2) { alu(4, rm(c, i, sz), (uint64_t)i->imm, 0, &f); take(c, &f, sz); return 1; }
        if (g == 2) { RMW(sz, v, ~v); return 1; }
        if (g == 3) { RMW(sz, v, (f = (fl_t){F_SUB, 0 - v, 0, v, 0}).res); take(c, &f, sz); return 1; }
        return muldiv(c, i);
    case 0xfe: case 0xff:
        if (g < 2) { uint32_t cy = cf(c); RMW(sz, v, (f = (fl_t){g ? F_DEC : F_INC, g ? v - 1 : v + 1, v, 1, cy}).res); take(c, &f, sz); return 1; }
        { uint64_t v = rm(c, i, 3); if (g == 6) push(c, v); else { if (g == 2) push(c, i->next); c->eip = v; } } return 1;
    case 0x131: { uint64_t v = a64_rdtsc(); c->r[0] = (uint32_t)v; c->r[2] = v >> 32; return 1; }
    case 0x1a2: a64_cpuid(c); return 1;
    case 0x1a3: bits_op(c, i, 0, get(c, i, i->reg, sz), 1); return 1; case 0x1ab: bits_op(c, i, 1, get(c, i, i->reg, sz), 1); return 1;
    case 0x1b3: bits_op(c, i, 2, get(c, i, i->reg, sz), 1); return 1; case 0x1bb: bits_op(c, i, 3, get(c, i, i->reg, sz), 1); return 1;
    case 0x1ba: bits_op(c, i, g - 4, (uint64_t)i->imm, 0); return 1;
    case 0x1a4: case 0x1a5: case 0x1ac: case 0x1ad: {
        uint32_t w = 8u << sz, n = (uint32_t)(op & 1 ? c->r[1] : (uint64_t)i->imm) & (sz == 3 ? 63 : 31); if (n > w) return 0;
        if (!n) { if (sz == 2 && !i->mem) set(c, i, i->rm, sz, c->r[i->rm]); return 1; }
        uint64_t a = rm(c, i, sz), b = get(c, i, i->reg, sz), r = n == w ? b : op < 0x1a8 ? a << n | b >> (w - n) : a >> n | b << (w - n);
        wrm(c, i, sz, r); flags(c, op < 0x1a8 ? F_SHL : F_SHR, sz, r, a, n, 0);
        raw(c, (all(c) & ~FL_OF) | (((a ^ r) & f_msb(sz)) ? FL_OF : 0)); return 1; }   /* overflow: the sign changed */
    case 0x1b0: case 0x1b1: {
        uint64_t want = c->r[0] & f_mask(sz), v, n = get(c, i, i->reg, sz); int ok;
        if (i->mem) { uint64_t a = ea(c, i); v = want; ok = cas(a, sz, &v, n); } else { v = get(c, i, i->rm, sz); ok = v == want; }
        set(c, i, 0, sz, v); if (!i->mem) set(c, i, i->rm, sz, ok ? n : v);   /* both are written either way: 32 bits clear the upper half */
        flags(c, F_SUB, sz, want - v, want, v, 0); return 1; }
    case 0x1b6: set(c, i, i->reg, sz, rm(c, i, 0)); return 1; case 0x1b7: set(c, i, i->reg, sz, rm(c, i, 1)); return 1;
    case 0x1be: set(c, i, i->reg, sz, (uint64_t)f_sext(rm(c, i, 0), 0)); return 1; case 0x1bf: set(c, i, i->reg, sz, (uint64_t)f_sext(rm(c, i, 1), 1)); return 1;
    case 0x1bc: case 0x1bd: {
        uint64_t v = rm(c, i, sz); uint32_t w = 8u << sz, old = all(c); int tz = op == 0x1bc, n = v ? tz ? __builtin_ctzll(v) : 63 - __builtin_clzll(v) : 0;
        if (i->rep == 0xf3) { uint32_t r = !v ? w : tz ? (uint32_t)n : w - 1 - (uint32_t)n; set(c, i, i->reg, sz, r); raw(c, (!v ? FL_CF : 0) | (!r ? FL_ZF : 0)); return 1; }   /* tzcnt, lzcnt */
        if (v) set(c, i, i->reg, sz, (uint64_t)n); raw(c, (old & ~FL_ZF) | (v ? 0 : FL_ZF)); return 1; }
    case 0x1c0: case 0x1c1: { uint64_t b = get(c, i, i->reg, sz), was = 0; RMW(sz, v, (was = v, alu(0, v, b, 0, &f))); if (i->mem || i->rm != i->reg) set(c, i, i->reg, sz, was); take(c, &f, sz); return 1; }
    case 0x1c7: {
        uint64_t a = ea(c, i); uint32_t old = all(c); int ok;
        if (sz == 3) { unsigned __int128 want = (unsigned __int128)c->r[2] << 64 | c->r[0], n = (unsigned __int128)c->r[1] << 64 | c->r[3]; if (a & 15) return 0;
            ok = __atomic_compare_exchange_n((unsigned __int128 *)(uintptr_t)a, &want, n, 0, 5, 5); if (!ok) { c->r[0] = (uint64_t)want; c->r[2] = (uint64_t)(want >> 64); } }
        else { uint64_t want = c->r[2] << 32 | (uint32_t)c->r[0]; ok = cas(a, 3, &want, c->r[1] << 32 | (uint32_t)c->r[3]); if (!ok) { c->r[0] = (uint32_t)want; c->r[2] = want >> 32; } }
        raw(c, (old & ~FL_ZF) | (ok ? FL_ZF : 0)); return 1; }
    }
    return op >= 0x200 ? sse4(c, i) : op >= 0x100 ? sse(c, i) || packed(c, i) : 0;
}
__attribute__((noreturn)) void jit_stop(uint64_t pc) {
    const uint8_t *b = (const uint8_t *)(uintptr_t)pc; const w64_mod *m = w64_mod_at(pc);
    fprintf(stderr, "w64: jit: an instruction with no answer yet at %#llx (%s):", (unsigned long long)pc, m ? m->name : "memory the program filled");
    for (int k = 0; k < 15; k++) fprintf(stderr, " %02x", b[k]);
    fprintf(stderr, "\n"); fflush(0); _exit(77);
}
__thread const ins *jit_at;                      /* the instruction step() is on, for a fault in it */
void jit_step(cpu_t *c, const ins *i) {
    jit_at = i; int ok = step(c, i); jit_at = 0; if (ok) return;
    int trap = i->op == 0xcc ? 0 : i->op == 0x10b ? 1 : (i->op == 0xf6 || i->op == 0xf7) && (i->reg & 7) > 5 ? 3 : -1;     /* int3, ud2, a division */
    if (trap >= 0) { c->eip = i->pc; jit_leave(); a64_trap(c, i->pc, trap); }
    jit_stop(i->pc);
}
#endif
