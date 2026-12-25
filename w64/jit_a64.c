/* arm64 code for w64/jit.c. The program's registers stay in registers from block to block, and so do its flags, in the
   lazy form of x86cpu.h. An instruction with no code of its own here is a call of jit_step.

   A block starts by comparing the program's bytes with those it was made from, so it is never stale, and a jump from
   one block to another can be tied once and stay. */
#ifdef DAISY_JIT
#include "jit.h"
#include <TargetConditionals.h>
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { ARENA = (TARGET_OS_IPHONE ? 32 : 120) << 20, ROOM = 16384, WAYS = 1 << 14 };      /* a branch reaches 128 MB */
static uint32_t *g_code, *g_p, *g_end; static ptrdiff_t g_alias;     /* where code runs; the next instruction; + g_alias: where it is written */
static const blk **g_all; static _Atomic uint32_t g_nall;            /* by address, which only grows */
static struct { uint64_t pc; const void *fn; } __attribute__((aligned(16))) g_ways[WAYS];
static uint32_t **g_tied; static size_t g_ntied, g_mtied;
static const uint32_t *g_enter, *g_leave, *g_leave0, *g_call; static uint32_t *g_first;

/* x19 is the cpu_t. x9 to x12, x16 and x17 are free within an instruction */
static const uint8_t H[16] = {20, 21, 22, 23, 24, 25, 26, 27, 28, 0, 1, 2, 3, 4, 5, 6};
enum { CPU = 19, FRES = 7, FA = 8, FB = 13, FOP_ = 14, FCF = 15, T0 = 9, T1, T2, T3, T4 = 16, T5, LR = 30, ZR = 31 };
#define OFF(f) ((uint32_t)offsetof(cpu_t, f))
#define XM(k) (OFF(x) + 16 * (uint32_t)(k))

/* ---------------------------------------------------------------- instructions */
static void put_at(uint32_t *at, uint32_t w) { *(uint32_t *)((uint8_t *)at + g_alias) = w; }
static void o(uint32_t w) { put_at(g_p++, w); }
static void ldst(uint32_t base, int shift, int r, uint32_t off) { o(base | off >> shift << 10 | CPU << 5 | (uint32_t)r); }
static void ldx(int r, uint32_t off) { ldst(0xf9400000u, 3, r, off); }
static void stx(int r, uint32_t off) { ldst(0xf9000000u, 3, r, off); }
static void ldw(int r, uint32_t off) { ldst(0xb9400000u, 2, r, off); }
static void stw(int r, uint32_t off) { ldst(0xb9000000u, 2, r, off); }
static void movi(int r, uint64_t v) {
    int first = 1;
    for (int h = 0; h < 4; h++) { uint32_t w = v >> 16 * h & 0xffff; if (!w && !(h == 3 && first)) continue; o((first ? 0xd2800000u : 0xf2800000u) | (uint32_t)h << 21 | w << 5 | (uint32_t)r); first = 0; }
}
enum { ADD = (int)0x8b000000, SUB = (int)0xcb000000, SUBS = (int)0xeb000000, AND = (int)0x8a000000, ANDS = (int)0xea000000, ORR = (int)0xaa000000, ORN = (int)0xaa200000, EOR = (int)0xca000000 };
static void op3(int base, int wide, int d, int n, int m, int lsl) { o((wide ? (uint32_t)base : (uint32_t)base & 0x7fffffffu) | (uint32_t)m << 16 | (uint32_t)lsl << 10 | (uint32_t)n << 5 | (uint32_t)d); }
static void mov(int wide, int d, int s) { if (d != s || !wide) op3(ORR, wide, d, ZR, s, 0); }
static void addi(int d, int n, int64_t v) {
    if (v > -4096 && v < 4096) o((v < 0 ? 0xd1000000u : 0x91000000u) | (uint32_t)(v < 0 ? -v : v) << 10 | (uint32_t)n << 5 | (uint32_t)d);
    else { movi(T5, (uint64_t)v); op3(ADD, 1, d, n, T5, 0); }
}
enum { UBFM = 0x53000000, SBFM = 0x13000000, BFM = 0x33000000 };
static void field(int base, int wide, int d, int n, int r, int s) { o((uint32_t)base | (wide ? 0x80400000u : 0) | (uint32_t)r << 16 | (uint32_t)s << 10 | (uint32_t)n << 5 | (uint32_t)d); }
static void b_to(const uint32_t *to) { o(0x14000000u | ((uint32_t)(to - g_p) & 0x3ffffff)); }
static void bl_to(const uint32_t *to) { o(0x94000000u | ((uint32_t)(to - g_p) & 0x3ffffff)); }
static uint32_t *b_cond(int cc) { o(0x54000000u | (uint32_t)cc); return g_p - 1; }
static void here(uint32_t *b, int cc) { put_at(b, 0x54000000u | ((uint32_t)(g_p - b) & 0x7ffff) << 5 | (uint32_t)cc); }
enum { EQ, NE, HS, LO, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE };
static void cset(int d, int cc) { o(0x9a9f07e0u | (uint32_t)(cc ^ 1) << 12 | (uint32_t)d); }
static void csel(int wide, int d, int yes, int no, int cc) { op3((int)0x9a800000u, wide, d, yes, no, 0); put_at(g_p - 1, *(uint32_t *)((uint8_t *)(g_p - 1) + g_alias) | (uint32_t)cc << 12); }

/* memory, in the order x86 promises where a program can depend on it: DAISY_A64_ORDER=light of docs/ARM64.md, which
   leaves out the stack and vector data. The ordered forms want an aligned address */
static void access(int store, int sz, int r, int a, int plain) {
    static const uint32_t P[2][4] = {{0x39400000u, 0x79400000u, 0xb9400000u, 0xf9400000u}, {0x39000000u, 0x79000000u, 0xb9000000u, 0xf9000000u}};
    static const uint32_t O[2][4] = {{0x38bfc000u, 0x78bfc000u, 0xb8bfc000u, 0xf8bfc000u}, {0x089ffc00u, 0x489ffc00u, 0x889ffc00u, 0xc89ffc00u}};
    uint32_t ra = (uint32_t)a << 5 | (uint32_t)r;
    if (plain) { o(P[store][sz] | ra); return; }
    if (sz) { o(0xf240001fu | (uint32_t)(sz - 1) << 10 | (uint32_t)a << 5); o(0x54000061u); }      /* tst a, #size - 1; b.ne 3 on */
    o(O[store][sz] | ra);
    if (sz) { o(0x14000003u); if (store) o(0xd5033bbfu); o(P[store][sz] | ra); if (!store) o(0xd50339bfu); }
}
static int is_stack(const ins *i) { return i->base == 4 && !i->gs; }
/* the operand's address: in d, or the register that already holds it */
static int address(const ins *i, int d) {
    int64_t k = i->disp + (i->rip ? (int64_t)i->next : 0); int have = i->base >= 0 ? H[i->base] : -1;
    if (i->index >= 0) { op3(ADD, 1, d, have < 0 ? ZR : have, H[i->index], i->scale); have = d; }
    if (have < 0) { movi(d, (uint64_t)k); have = d; } else if (k) { addi(d, have, k); have = d; }
    if (i->gs) { ldx(T5, OFF(fsbase)); op3(ADD, 1, d, have, T5, 0); have = d; }
    return have;
}
/* a register operand, possibly with other bits above its size; t: for ah, ch, dh, bh */
static int part(const ins *i, int r, int sz, int t) { if (sz || i->rex || r < 4 || r > 7) return H[r]; field(UBFM, 0, t, H[r - 4], 8, 15); return t; }
static void set(const ins *i, int r, int sz, int s) {
    if (sz > 1) mov(sz == 3, H[r], s); else if (sz) field(BFM, 1, H[r], s, 0, 15);
    else if (!i->rex && r > 3 && r < 8) field(BFM, 1, H[r - 4], s, 56, 7); else field(BFM, 1, H[r], s, 0, 7);
}
/* the r/m operand, read (its address then in *a) and written */
static int from(const ins *i, int sz, int t, int *a) { if (!i->mem) return part(i, i->rm, sz, t); *a = address(i, T1); access(0, sz, t, *a, is_stack(i)); return t; }
static void to(const ins *i, int sz, int s, int a) { if (i->mem) access(1, sz, s, a, is_stack(i)); else set(i, i->rm, sz, s); }

/* ---------------------------------------------------------------- flags */
static int g_known;                              /* the FOP the flags have, where this block knows it, or -1 */
static void flags(int kind, int sz) { g_known = FOP(kind, sz); movi(FOP_, (uint64_t)g_known); }
/* what an instruction does with the flags: writes them all without reading them, leaves them alone, or anything else */
enum { READS, WRITES, LEAVES };
static int effect(const ins *i) {
    int op = i->op, g = i->reg & 7, k = op >> 3;
    if (op < 0x40) return k == 2 || k == 3 ? READS : WRITES;
    if (op >= 0x80 && op < 0x84) return g == 2 || g == 3 ? READS : WRITES;
    if (op == 0x84 || op == 0x85 || op == 0xa8 || op == 0xa9 || op == 0x69 || op == 0x6b || op == 0x1af || op == 0x12e || op == 0x12f) return WRITES;
    if (op == 0xf6 || op == 0xf7) return g == 2 || g > 5 ? LEAVES : WRITES;
    if (op == 0xc0 || op == 0xc1) return g > 3 && i->imm & (i->sz == 3 ? 63 : 31) ? WRITES : READS;
    if (op == 0xd0 || op == 0xd1) return g > 3 ? WRITES : READS;
    if ((op >= 0x50 && op < 0x60) || op == 0x63 || op == 0x68 || op == 0x6a || (op >= 0x86 && op < 0x9a) || (op >= 0xb0 && op < 0xc0) || op == 0xc6 || op == 0xc7 || op == 0xc9 || (op == 0xff && g == 6)) return LEAVES;
    if (op == 0x1b6 || op == 0x1b7 || op == 0x1be || op == 0x1bf || op == 0x11f || (op >= 0x1c8 && op < 0x1d0)) return LEAVES;
    if (op >= 0x100 && op < 0x200 && ((op & 0xff) < 0x18 || ((op & 0xf0) == 0x20) || ((op & 0xff) >= 0x50 && (op & 0xff) < 0x80) || (op >= 0x1d0) || op == 0x1c6 || op == 0x1c2)) return LEAVES;
    return READS;
}
static void compare(int sz, int a, int b) {
    if (sz > 1) op3(SUBS, sz == 3, ZR, a, b, 0); else { int n = 32 - (8 << sz); op3(ORR, 0, T4, ZR, a, n); op3(SUBS, 0, ZR, T4, b, n); }
}
/* the arm64 condition that is x86's cc, once this code has run; -1: only f_cond can say */
static int condition(int cc) {
    static const int8_t sub[8] = {VS, LO, EQ, LS, MI, -1, LT, LE}; static const uint16_t raw[8] = {FL_OF, FL_CF, FL_ZF, FL_CF | FL_ZF, FL_SF, FL_PF, 0, 0};
    int k = g_known >> 2, sz = g_known & 3, c = cc >> 1, no = cc & 1;
    if (g_known < 0) return -1;
    if (k == F_RAW) { if (!raw[c]) return -1; movi(T4, raw[c]); op3(ANDS, 0, ZR, FRES, T4, 0); return NE ^ no; }
    if (k == F_ADD && c == 1) { compare(sz, FRES, FA); return LO ^ no; }
    if (sub[c] < 0) return -1;
    if (k == F_SUB) compare(sz, FA, FB); else if (k == F_LOGIC || c == 2 || c == 4) compare(sz, FRES, ZR); else return -1;
    return sub[c] ^ no;
}
static int holds(const cpu_t *c, uint64_t cc) { return f_cond((int)cc, c->fop, c->fres, c->fa, c->fb, c->fcf); }
static void call(const void *f, uint64_t arg) { movi(T0, arg); movi(T1, (uint64_t)(uintptr_t)f); bl_to(g_call); }   /* f(cpu_t, arg), its result in T0 */
static int any_condition(int cc) { int k = condition(cc); if (k >= 0) return k; call((const void *)holds, (uint64_t)cc); compare(2, T0, ZR); return NE; }

/* ---------------------------------------------------------------- out of a block */
/* to an address known now: back to w64/jit.c, until it ties the first instruction here to the block there. old: the way
   from a block to the version of it that was made when the program wrote over the code */
static void go_(uint64_t pc, int old) {
    uint32_t *jump = g_p; o(0x14000001u); movi(T0, pc); stx(T0, OFF(eip));
    uint32_t back = (uint32_t)((jump - g_p) * 4 + old); o(0x10000000u | (back & 3) << 29 | (back >> 2 & 0x7ffff) << 5 | T1); b_to(g_leave);      /* adr t1, jump + old */
}
static void go(uint64_t pc) { go_(pc, 0); }
/* to the address in T0 */
static void go_t0(void) {
    op3(EOR, 1, T1, T0, T0, 0); put_at(g_p - 1, 0xca400000u | T0 << 16 | 12 << 10 | T0 << 5 | T1);                       /* eor t1, t0, t0, lsr #12 */
    movi(T2, (uint64_t)(uintptr_t)g_ways); field(UBFM, 1, T1, T1, 0, __builtin_ctz(WAYS) - 1); op3(ADD, 1, T1, T2, T1, 4);
    o(0xa9400000u | T3 << 10 | T1 << 5 | T2); op3(SUBS, 1, ZR, T2, T0, 0); uint32_t *miss = b_cond(NE); o(0xd61f0000u | T3 << 5);   /* ldp t2, t3, [t1]; br t3 */
    here(miss, NE); stx(T0, OFF(eip)); b_to(g_leave0);
}
static void push(int r) { addi(T1, H[4], -8); access(1, 3, r, T1, 1); mov(1, H[4], T1); }
static void pop(int r) { access(0, 3, r, H[4], 1); addi(H[4], H[4], 8); }

/* ---------------------------------------------------------------- SSE: the registers are in cpu_t, v0 and v1 are free */
enum { LD_Q = 0x3dc00000, ST_Q = 0x3d800000, LD_D = (int)0xfd400000, ST_D = (int)0xfd000000, LD_S = (int)0xbd400000, ST_S = (int)0xbd000000 };
static void vec(int base, int v, int n, uint32_t off) { o((uint32_t)base | off / (base == LD_Q || base == ST_Q ? 16 : base == LD_D || base == ST_D ? 8 : 4) << 10 | (uint32_t)n << 5 | (uint32_t)v); }
static int ld_n(int n) { return n == 16 ? LD_Q : n == 8 ? LD_D : LD_S; }
static int st_n(int n) { return n == 16 ? ST_Q : n == 8 ? ST_D : ST_S; }
static void source(const ins *i, int n) { if (i->mem) vec(ld_n(n), 1, address(i, T1), 0); else vec(ld_n(n), 1, CPU, XM(i->rm)); }
static void both(const ins *i, int n) { source(i, n); vec(LD_Q, 0, CPU, XM(i->reg)); }
/* d = d op s on whole registers, all with 66 in front */
static uint32_t whole(int op) {
    static const struct { uint16_t op; uint32_t a64; } t[] = {
        {0x1fc, 0x4e208400}, {0x1fd, 0x4e608400}, {0x1fe, 0x4ea08400}, {0x1d4, 0x4ee08400}, {0x1f8, 0x6e208400}, {0x1f9, 0x6e608400}, {0x1fa, 0x6ea08400}, {0x1fb, 0x6ee08400},   /* add, sub */
        {0x174, 0x6e208c00}, {0x175, 0x6e608c00}, {0x176, 0x6ea08c00}, {0x164, 0x4e203400}, {0x165, 0x4e603400}, {0x166, 0x4ea03400},                                             /* cmeq, cmgt */
        {0x160, 0x4e003800}, {0x161, 0x4e403800}, {0x162, 0x4e803800}, {0x16c, 0x4ec03800}, {0x168, 0x4e007800}, {0x169, 0x4e407800}, {0x16a, 0x4e807800}, {0x16d, 0x4ec07800},   /* zip1, zip2 */
        {0x114, 0x4ec03800}, {0x115, 0x4ec07800}, {0x1d5, 0x4e609c00}, {0x240, 0x4ea09c00},                                                                                      /* mul */
        {0x1da, 0x6e206c00}, {0x1de, 0x6e206400}, {0x1ea, 0x4e606c00}, {0x1ee, 0x4e606400}, {0x1e0, 0x6e201400}, {0x1e3, 0x6e601400},                                             /* min, max, rhadd */
        {0x1dc, 0x6e200c00}, {0x1dd, 0x6e600c00}, {0x1ec, 0x4e200c00}, {0x1ed, 0x4e600c00}, {0x1d8, 0x6e202c00}, {0x1d9, 0x6e602c00}, {0x1e8, 0x4e202c00}, {0x1e9, 0x4e602c00},   /* qadd, qsub */
        {0x1db, 0x4e201c00}, {0x1eb, 0x4ea01c00}, {0x1ef, 0x6e201c00}, {0x154, 0x4e201c00}, {0x156, 0x4ea01c00}, {0x157, 0x6e201c00}};                                            /* and, orr, eor */
    for (unsigned k = 0; k < sizeof t / sizeof *t; k++) if (t[k].op == op) return t[k].a64;
    return 0;
}
static int emit_sse(const ins *i) {
    int op = i->op, k = i->rep == 0xf3 ? 1 : i->rep == 0xf2 ? 2 : i->pre66 ? 3 : 0, n = k == 1 ? 4 : k == 2 ? 8 : 16, gp = i->rex & 8 ? 3 : 2, a = 0; uint32_t w;
    switch (op) {
    case 0x110: source(i, n); vec(n == 16 || i->mem ? ST_Q : st_n(n), 1, CPU, XM(i->reg)); return 1;                      /* a load of one number clears the rest */
    case 0x128: case 0x16f: source(i, 16); vec(ST_Q, 1, CPU, XM(i->reg)); return 1;
    case 0x111: case 0x129: case 0x17f: case 0x1d6:
        if (op == 0x1d6) { if (!i->mem) return 0; n = 8; } else if (op != 0x111) n = 16;
        vec(ld_n(n), 0, CPU, XM(i->reg)); if (i->mem) vec(st_n(n), 0, address(i, T1), 0); else vec(st_n(n), 0, CPU, XM(i->rm)); return 1;
    case 0x16e: { int r = from(i, gp, T0, &a); o((gp == 3 ? 0x9e670000u : 0x1e270000u) | (uint32_t)r << 5); vec(ST_Q, 0, CPU, XM(i->reg)); return 1; }              /* fmov */
    case 0x17e: if (k == 1) { source(i, 8); vec(ST_Q, 1, CPU, XM(i->reg)); return 1; }
        if (gp == 3) ldx(T0, XM(i->reg)); else ldw(T0, XM(i->reg)); if (i->mem) a = address(i, T1); to(i, gp, T0, a); return 1;
    case 0x12a: { int r = from(i, gp, T0, &a); o((gp == 3 ? 0x9e220000u : 0x1e220000u) | (k == 2 ? 0x400000u : 0) | (uint32_t)r << 5); vec(st_n(n), 0, CPU, XM(i->reg)); return 1; }   /* scvtf */
    case 0x151: case 0x158: case 0x159: case 0x15c: case 0x15e: {
        if (!A64_NANS) return 0;
        static const uint32_t one[] = {0x1e202800, 0x1e200800, 0x1e203800, 0x1e201800}, all[] = {0x4e20d400, 0x6e20dc00, 0x4ea0d400, 0x6e20fc00};                /* fadd fmul fsub fdiv */
        int e = op == 0x158 ? 0 : op == 0x159 ? 1 : op == 0x15c ? 2 : 3; uint32_t dbl = k > 1 ? 0x400000u : 0; both(i, n);
        if (op == 0x151) o((n == 16 ? 0x6ea1f800u : 0x1e21c000u) | dbl | 1 << 5); else o((n == 16 ? all[e] : one[e]) | dbl | 1 << 16);
        vec(st_n(n), 0, CPU, XM(i->reg)); return 1; }
    case 0x12e: case 0x12f:                      /* ucomis, comis: flags as a word */
        if (i->rep) return 0;
        both(i, k == 3 ? 8 : 4); o((k == 3 ? 0x1e602000u : 0x1e202000u) | 1 << 16);
        movi(T0, FL_ZF); movi(T1, FL_CF); movi(T2, FL_ZF | FL_PF | FL_CF); csel(1, FRES, T0, ZR, EQ); csel(1, FRES, T1, FRES, MI); csel(1, FRES, T2, FRES, VS); flags(F_RAW, 2); return 1;
    case 0x1df: case 0x155: both(i, 16); o(0x4e601c00u | 0 << 16 | 1 << 5); vec(ST_Q, 0, CPU, XM(i->reg)); return 1;       /* bic */
    }
    if (op == 0x114 || op == 0x115) { if (k != 3) return 0; }
    if (!(w = whole(op))) return 0;
    both(i, 16); o(w | 1 << 16); vec(ST_Q, 0, CPU, XM(i->reg)); return 1;
}

/* ---------------------------------------------------------------- one instruction. live: something reads its flags. 0: jit_step does it */
/* d = a op b into the destination, with the flags of kind if they are read. d < 0: the r/m operand */
static void result(const ins *i, int live, int kind, int d, int r, int a, int b, int at) {
    if (live) { if (kind != F_LOGIC) { mov(1, FA, a); mov(1, FB, b); } flags(kind, i->sz); }
    if (d == -1) to(i, i->sz, r, at); else if (d >= 0) set(i, d, i->sz, r);
}
static int emit_alu(const ins *i, int live) {
    static const int insn[8] = {ADD, ORR, 0, 0, AND, SUB, EOR, SUB}; static const uint8_t kind[8] = {F_ADD, F_LOGIC, 0, 0, F_LOGIC, F_SUB, F_LOGIC, F_SUB};
    int op = i->op, sz = i->sz, k, form, at = 0, a, b, imm = live ? FB : T2;               /* form: 0 r/m, r  1 r, r/m  2 r/m, imm  3 acc, imm */
    if (op < 0x40) { k = op >> 3; form = (op & 7) >> 1; if (form == 2) form = 3; } else if (op == 0x84 || op == 0x85) { k = 8; form = 0; } else if (op == 0xa8 || op == 0xa9) { k = 8; form = 3; }
    else if (op == 0xf6 || op == 0xf7) { k = 8; form = 2; } else { k = i->reg & 7; form = 2; }
    if (k == 2 || k == 3) return 0;
    int keep = k > 6, d = keep ? -2 : form == 1 ? i->reg : form == 3 ? 0 : -1; if (k == 8) k = 4;
    if (keep && !live) { if (i->mem) from(i, sz, T0, &at); return 1; }
    if (form == 3) a = H[0]; else a = from(i, sz, T0, &at);
    if (form > 1) { movi(imm, (uint64_t)i->imm); b = imm; } else b = part(i, i->reg, sz, T2);
    if (form == 1) { int t = a; a = b; b = t; }
    int direct = !live && sz > 1 && !keep && !(d == -1 && i->mem), r = live ? FRES : direct ? H[d == -1 ? i->rm : d] : T3;
    /* the flags' own registers change only after a store that can fault */
    if (live && d == -1 && i->mem) { op3(insn[k], sz == 3, T3, a, b, 0); access(1, sz, T3, at, is_stack(i)); mov(1, FRES, T3); d = -2; }
    else op3(insn[k], sz == 3, r, a, b, 0);
    result(i, live, kind[k], direct ? -2 : d, r, a, b, at); return 1;
}
static int emit_unary(const ins *i, int live) {  /* f6 f7 /2 /3, fe ff /0 /1: not neg inc dec */
    int sz = i->sz, g = i->reg & 7, w = sz == 3, at = 0, neg = i->op < 0xf8;
    if (!neg && live) { int k = any_condition(2); cset(T3, k); mov(1, FCF, T3); }
    int a = from(i, sz, T0, &at);
    if (neg) { op3(g == 2 ? ORN : SUB, w, T3, ZR, a, 0); live = live && g == 3; } else { movi(T2, 1); op3(g ? SUB : ADD, w, T3, a, T2, 0); }
    if (i->mem) access(1, sz, T3, at, is_stack(i));
    if (live) { mov(1, FRES, T3); if (neg) { movi(FA, 0); mov(1, FB, a); } else { mov(1, FA, a); movi(FB, 1); } flags(neg ? F_SUB : g ? F_DEC : F_INC, sz); }
    if (!i->mem) set(i, i->rm, sz, T3);
    return 1;
}
static int emit_shift(const ins *i, int live) {
    int sz = i->sz, g = i->reg & 7, w = sz == 3, top = w ? 63 : 31, at = 0, by_cl = i->op >= 0xd2, n = i->op < 0xc2 ? (int)i->imm & top : 1;
    if (sz < 2 || g < 4 || (by_cl && live) || !n) return 0;
    int a = from(i, sz, T0, &at);
    if (by_cl) op3((int)(g == 5 ? 0x9ac02400u : g == 7 ? 0x9ac02800u : 0x9ac02000u), w, T3, a, H[1], 0);                  /* lsrv asrv lslv: by the same number of bits */
    else if (g == 5) field(UBFM, w, T3, a, n, top); else if (g == 7) field(SBFM, w, T3, a, n, top); else field(UBFM, w, T3, a, (top + 1 - n) & top, top - n);
    if (i->mem) access(1, sz, T3, at, is_stack(i));
    if (live) { mov(1, FRES, T3); mov(1, FA, a); movi(FB, (uint64_t)n); flags(g == 5 ? F_SHR : g == 7 ? F_SAR : F_SHL, sz); }
    if (!i->mem) set(i, i->rm, sz, T3);
    return 1;
}
static int emit_imul(const ins *i, int live) {
    int sz = i->sz, w = sz == 3, at = 0; if (sz < 2) return 0;
    int a = from(i, sz, T0, &at), b = H[i->reg]; if (i->op != 0x1af) { movi(T2, (uint64_t)i->imm); b = T2; }
    if (!live) { op3((int)0x9b007c00u, w, H[i->reg], a, b, 0); return 1; }
    if (w) { op3((int)0x9b007c00u, 1, T3, a, b, 0); op3((int)0x9b407c00u, 1, T4, a, b, 0); o(0xeb80fc1fu | T3 << 16 | T4 << 5); }      /* mul, smulh; cmp high, low, asr #63 */
    else { o(0x9b207c00u | (uint32_t)b << 16 | (uint32_t)a << 5 | T4); mov(0, T3, T4); o(0xeb20c01fu | T3 << 16 | T4 << 5); }           /* smull; cmp product, low, sxtw */
    cset(FB, NE); movi(FA, 0); mov(1, FRES, T3); flags(F_MUL, sz); set(i, i->reg, sz, T3); return 1;
}
static int emit(const ins *i, int live) {
    int op = i->op, sz = i->sz, w = sz == 3, g = i->reg & 7, lowr = (op & 7) | (i->rex & 1) << 3, at = 0; if (i->lock) return 0;
    if (op < 0x40 || op == 0x80 || op == 0x81 || op == 0x83 || op == 0x84 || op == 0x85 || op == 0xa8 || op == 0xa9 || ((op == 0xf6 || op == 0xf7) && g < 2)) return emit_alu(i, live);
    if (((op == 0xf6 || op == 0xf7) && (g == 2 || g == 3)) || ((op == 0xfe || op == 0xff) && g < 2)) return emit_unary(i, live);
    if (op == 0xc0 || op == 0xc1 || (op >= 0xd0 && op < 0xd4)) return emit_shift(i, live);
    if (op >= 0x50 && op < 0x58) { push(H[lowr]); return 1; }
    if (op >= 0x58 && op < 0x60) { pop(T0); mov(1, H[lowr], T0); return 1; }
    if ((op >= 0x70 && op < 0x80) || (op >= 0x180 && op < 0x190)) { int k = any_condition(op & 15); uint32_t *yes = b_cond(k); go(i->next); here(yes, k); go(i->next + (uint64_t)i->imm); return 1; }
    if (op >= 0x140 && op < 0x150) { if (sz < 2) return 0; int k = condition(op & 15); if (k < 0) return 0; int s = from(i, sz, T0, &at); csel(w, H[i->reg], s, H[i->reg], i->mem ? condition(op & 15) : k); return 1; }
    if (op >= 0x190 && op < 0x1a0) { int k = condition(op & 15); if (k < 0) return 0; cset(T0, k); if (i->mem) at = address(i, T1); to(i, 0, T0, at); return 1; }
    if (op >= 0xb0 && op < 0xc0) { if (sz > 1) movi(H[lowr], w ? (uint64_t)i->imm : (uint32_t)i->imm); else { movi(T0, (uint64_t)i->imm & 0xffff); set(i, lowr, sz, T0); } return 1; }
    if (op >= 0x1c8 && op < 0x1d0) { if (sz < 2) return 0; o((w ? 0xdac00c00u : 0x5ac00800u) | (uint32_t)H[lowr] << 5 | H[lowr]); return 1; }          /* rev */
    switch (op) {
    case 0x88: case 0x89: if (i->mem) at = address(i, T1); to(i, sz, part(i, i->reg, sz, T0), at); return 1;
    case 0x8a: case 0x8b: set(i, i->reg, sz, from(i, sz, T0, &at)); return 1;
    case 0xc6: case 0xc7: if (i->mem) at = address(i, T1); movi(T0, (uint64_t)i->imm); to(i, sz, T0, at); return 1;
    case 0x8d: { ins j = *i; j.gs = 0; if (sz < 2) return 0; mov(w, H[i->reg], address(&j, T1)); return 1; }
    case 0x63: { int s = from(i, 2, T0, &at); if (w) field(SBFM, 1, H[i->reg], s, 0, 31); else if (sz == 2) mov(0, H[i->reg], s); else return 0; return 1; }
    case 0x1b6: case 0x1b7: if (sz < 2) return 0; field(UBFM, 0, H[i->reg], from(i, op & 1, T0, &at), 0, op & 1 ? 15 : 7); return 1;
    case 0x1be: case 0x1bf: if (sz < 2) return 0; field(SBFM, w, H[i->reg], from(i, op & 1, T0, &at), 0, op & 1 ? 15 : 7); return 1;
    case 0x69: case 0x6b: case 0x1af: return emit_imul(i, live);
    case 0x68: case 0x6a: movi(T0, (uint64_t)i->imm); push(T0); return 1;
    case 0x87: if (i->mem || sz < 2) return 0; mov(1, T0, H[i->rm]); mov(w, H[i->rm], H[i->reg]); mov(w, H[i->reg], T0); return 1;
    case 0x90: case 0x11f: return 1;
    case 0x98: if (sz < 2) return 0; field(SBFM, w, H[0], H[0], 0, w ? 31 : 15); return 1;
    case 0x99: if (sz < 2) return 0; field(SBFM, w, H[2], H[0], w ? 63 : 31, w ? 63 : 31); return 1;
    case 0xc9: access(0, 3, T0, H[5], 1); addi(H[4], H[5], 8); mov(1, H[5], T0); return 1;
    case 0xc2: case 0xc3: pop(T0); if (i->imm) addi(H[4], H[4], i->imm); go_t0(); return 1;
    case 0xe8: movi(T0, i->next); push(T0); go(i->next + (uint64_t)i->imm); return 1;
    case 0xe9: case 0xeb: go(i->next + (uint64_t)i->imm); return 1;
    case 0xff: { int s = from(i, 3, T0, &at); mov(1, T0, s); if (g == 6) { push(T0); return 1; } if (g == 2) { movi(T2, i->next); push(T2); } go_t0(); return 1; }
    }
    return op >= 0x100 ? emit_sse(i) : 0;
}

/* ---------------------------------------------------------------- blocks */
static void registers(int store) {               /* the program's registers and flags, to or from cpu_t */
    for (uint32_t k = 0; k < 16; k += 2) o((store ? 0xa9000000u : 0xa9400000u) | (OFF(r) / 8 + k) << 15 | (uint32_t)H[k + 1] << 10 | CPU << 5 | H[k]);
    void (*x)(int, uint32_t) = store ? stx : ldx, (*v)(int, uint32_t) = store ? stw : ldw;
    x(FRES, OFF(fres)); x(FA, OFF(fa)); x(FB, OFF(fb)); v(FOP_, OFF(fop)); v(FCF, OFF(fcf));
}
static void saved(int store) {                   /* x19 to x30 of ours, above the stack pointer */
    for (uint32_t k = 0; k < 6; k++) o((store ? 0xa9000000u : 0xa9400000u) | 2 * k << 15 | (20 + 2 * k) << 10 | 31 << 5 | (19 + 2 * k));
}
static void made(const uint32_t *from) { sys_icache_invalidate((void *)(uintptr_t)from, (size_t)(g_p - from) * 4); }
static void way(uint64_t k, uint64_t pc, const void *fn) { __asm__("stp %1, %2, [%0]" : : "r"(&g_ways[k]), "r"(pc), "r"(fn) : "memory"); }
static void no_ways(void) { for (uint64_t k = 0; k < WAYS; k++) way(k, k == 2 ? 0 : 2, 0); }                               /* an address whose place is elsewhere: never a match */
static void begin(void) {
    const char *e = getenv("W64_JIT"), *kb = getenv("W64_JITKB"); size_t n = kb && *kb ? (size_t)atoi(kb) << 10 : ARENA;          /* W64_JITKB: a small one, for tests */
    uint8_t *m = e && !strcmp(e, "interp") ? 0 : jit_memory(n, &g_alias); if (!m) return;
    if (!(g_all = calloc(n / 64, sizeof *g_all))) return;
    g_code = g_p = (uint32_t *)m;
    g_enter = g_p; o(0xd10183ffu); saved(1); mov(1, CPU, 0); mov(1, T4, 1); registers(0); o(0xd61f0000u | T4 << 5);          /* sub sp, sp, #96; br fn */
    g_leave0 = g_p; movi(T1, 0); g_leave = g_p; registers(1); mov(1, 0, T1); saved(0); o(0x910183ffu); o(0xd65f03c0u);
    g_call = g_p; registers(1); o(0xf81f0ffeu); mov(1, 0, CPU); mov(1, 1, T0); o(0xd63f0000u | T1 << 5); mov(1, T0, 0); registers(0); o(0xf84107feu); o(0xd65f03c0u);   /* str x30, [sp, #-16]!; blr; ldr x30, [sp], #16 */
    made(g_code); no_ways(); g_first = g_p; g_end = g_code + n / 4;
}
static void check(const blk *b) {                /* on, if the program's bytes are the ones in b->src */
    uint32_t n = 8; while (n > b->bytes) n /= 2;
    uint32_t load = (n == 8 ? 0xf8400000u : n == 4 ? 0xb8400000u : n == 2 ? 0x78400000u : 0x38400000u);                 /* ldur */
    movi(T0, b->pc); movi(T3, (uint64_t)(uintptr_t)b->src);
    for (uint32_t k = 0; k < b->bytes; k += n) {
        uint32_t at = k + n > b->bytes ? b->bytes - n : k;                                                               /* the last piece overlaps the one before */
        o(load | at << 12 | T0 << 5 | T1); o(load | at << 12 | T3 << 5 | T2);
        if (!k) op3(SUBS, 1, ZR, T1, T2, 0); else o(0xfa400000u | T2 << 16 | EQ << 12 | T1 << 5);                         /* cmp; ccmp t1, t2, #0, eq */
    }
    uint32_t *ok = b_cond(EQ); go_(b->pc, 1); here(ok, EQ);
}
/* Before the program starts, where a debugger is needed for it and may not stay. 1: code will be compiled. */
int w64_jit_prepare(void) { static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; pthread_mutex_lock(&m); if (!g_end) begin(); pthread_mutex_unlock(&m); return g_end != 0; }
static void last_chance(void) { w64_jit_prepare(); }
int jit_compile(blk *b) {
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, last_chance);
    if (!g_end || g_end - g_p < ROOM / 4) return 0;
    uint8_t live[JIT_LONGEST]; uint16_t *at = malloc(sizeof *at * (size_t)b->n); if (!at) abort();
    for (int k = b->n - 1, l = 1; k >= 0; k--) { int e = effect(&b->in[k]); live[k] = (uint8_t)l; if (e == WRITES) l = 0; else if (e == READS) l = 1; }
    const uint32_t *fn = g_p; check(b); g_known = -1;
    for (int k = 0; k < b->n; k++) {
        const ins *i = &b->in[k]; at[k] = (uint16_t)(g_p - fn); if (emit(i, live[k])) continue;
        call((const void *)jit_step, (uint64_t)(uintptr_t)i); if (effect(i) != LEAVES) g_known = -1;
        if (jit_ends(i)) { ldx(T0, OFF(eip)); go_t0(); }
    }
    const ins *last = &b->in[b->n - 1]; if (!jit_ends(last)) go(last->next);
    made(fn); b->fn = fn; b->at = at; g_all[g_nall] = b; g_nall++; return 1;
}
uint32_t *jit_enter(cpu_t *c, const blk *b) { return ((uint32_t *(*)(cpu_t *, const void *))(uintptr_t)g_enter)(c, b->fn); }
void jit_tie(uint32_t *jump, const blk *to) {
    int old = (uintptr_t)jump & 1; jump = (uint32_t *)((uintptr_t)jump & ~1ull);
    if (old && (const uint32_t *)to->fn < jump) return;                 /* versions lead only to newer ones, or two could lead to each other for ever */
    if (g_ntied == g_mtied) { g_mtied = g_mtied ? 2 * g_mtied : 1024; if (!(g_tied = realloc(g_tied, g_mtied * sizeof *g_tied))) abort(); }
    g_tied[g_ntied++] = jump; put_at(jump, 0x14000000u | ((uint32_t)((const uint32_t *)to->fn - jump) & 0x3ffffff)); sys_icache_invalidate(jump, 4);
}
void jit_untie(void) {
    for (size_t k = 0; k < g_ntied; k++) { put_at(g_tied[k], 0x14000001u); sys_icache_invalidate(g_tied[k], 4); }
    g_ntied = 0; no_ways();
}
void jit_empty(void) { g_nall = 0; g_p = g_first; no_ways(); }                                                            /* again: a thread may have been at jit_way */
void jit_way(const blk *b) { way((b->pc ^ b->pc >> 12) & (WAYS - 1), b->pc, b->fn); }
int w64_jit_fault(cpu_t *c, uint64_t pc, const uint64_t *x) {
    if (jit_at) { c->eip = jit_at->pc; jit_at = 0; jit_leave(); return 1; }          /* registers() was before the call, and an instruction changes them after its accesses */
    uint32_t lo = 0, hi = g_nall; while (lo < hi) { uint32_t m = (lo + hi) / 2; if ((uint64_t)(uintptr_t)g_all[m]->fn <= pc) lo = m + 1; else hi = m; }
    if (!lo || pc >= (uint64_t)(uintptr_t)g_end) return 0;
    const blk *b = g_all[lo - 1]; uint64_t w = (pc - (uint64_t)(uintptr_t)b->fn) / 4; int k = b->n - 1; while (k && b->at[k] > w) k--;
    for (int r = 0; r < 16; r++) c->r[r] = x[H[r]];
    c->fres = x[FRES]; c->fa = x[FA]; c->fb = x[FB]; c->fop = (uint32_t)x[FOP_]; c->fcf = (uint32_t)x[FCF];
    c->eip = b->in[k].pc; jit_leave(); return 1;
}
size_t jit_used(void) { return g_end ? (size_t)(g_p - g_code) * 4 : 0; }
#endif
