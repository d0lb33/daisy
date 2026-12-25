/* A program that writes machine code and runs it. The same source is built twice: as a 64-bit Windows program, which
   goes through tools/daisy64.py with DAISY_JIT=1, and as an Intel Mac program (HOST), which runs the same bytes on the
   processor or under Rosetta. Both print the same text if w64/jit.c gives each instruction its meaning
   (tests/jit/run.sh). Flags an instruction leaves undefined are masked. */
#ifndef SEED
#define SEED 88172645463325252ull
#endif
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32; typedef unsigned long long u64; typedef long long i64;
#ifdef HOST
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#define ABI __attribute__((ms_abi))
static u8 *code_memory(u32 n) { return mmap(0, n, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0); }
static u8 *split_memory(u32 n) { return code_memory(n); }
static void seal(u8 *p, u32 n) { (void)p; (void)n; }
#include <pthread.h>
static void at_once(void *(*f)(void *), void **a, int n) { pthread_t t[8]; for (int k = 0; k < n; k++) pthread_create(&t[k], 0, f, a[k]); for (int k = 0; k < n; k++) pthread_join(t[k], 0); }
#define THREAD void *
static u32 now(void) { return (u32)(clock() / (CLOCKS_PER_SEC / 1000)); }
#else
#define ABI
int printf(const char *, ...); void *memcpy(void *, const void *, u64); void *memset(void *, int, u64);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, u64, u32, u32); __declspec(dllimport) int __stdcall VirtualProtect(void *, u64, u32, u32 *);
__declspec(dllimport) int __stdcall FlushInstructionCache(void *, const void *, u64); __declspec(dllimport) u32 __stdcall GetTickCount(void);
__declspec(dllimport) void __stdcall ExitProcess(u32);
static u8 *code_memory(u32 n) { return VirtualAlloc(0, n, 0x3000, 0x40); }
static u8 *split_memory(u32 n) { return VirtualAlloc(0, n, 0x3000, 4); }          /* written first, made executable after */
static void seal(u8 *p, u32 n) { u32 old; if (!VirtualProtect(p, n, 0x20, &old)) printf("VirtualProtect failed\n"); FlushInstructionCache((void *)-1, p, n); }
static u32 now(void) { return GetTickCount(); }
#define THREAD unsigned long
__declspec(dllimport) void *__stdcall CreateThread(void *, u64, unsigned long (*)(void *), void *, u32, u32 *); __declspec(dllimport) u32 __stdcall WaitForSingleObject(void *, u32);
static void at_once(unsigned long (*f)(void *), void **a, int n) { void *t[8]; for (int k = 0; k < n; k++) t[k] = CreateThread(0, 0, f, a[k], 0, 0); for (int k = 0; k < n; k++) WaitForSingleObject(t[k], ~0u); }
#endif
typedef struct { u64 r[16], fl; u8 x[4][16] __attribute__((aligned(16))); u8 m[64] __attribute__((aligned(16))); } ctx;
static u8 *g_c, *p, *g_i, *g_e; static u64 g_seed = SEED;
static u64 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return g_seed; }
static u64 value(void) { static const u64 odd[] = {0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000u, 0xffffffffu, 0x7fffffffffffffffull, 0x8000000000000000ull, ~0ull}; return rnd() & 1 ? odd[rnd() % 14] : rnd() >> (rnd() & 63); }
static void b(int n, ...) { __builtin_va_list a; __builtin_va_start(a, n); while (n--) *p++ = (u8)__builtin_va_arg(a, int); __builtin_va_end(a); }
static void d32(u32 v) { memcpy(p, &v, 4); p += 4; }
static void d64(u64 v) { memcpy(p, &v, 8); p += 8; }
/* mov r, [r15 + 8r] or back; r15 holds the ctx */
static void slot(int store, int r) { b(4, 0x49 | (r > 7) << 2, store ? 0x89 : 0x8b, 0x47 | (r & 7) << 3, 8 * r); }
static const int used[] = {0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14};
static void begin(void) {
    p = g_c; b(4, 0x53, 0x55, 0x56, 0x57); b(8, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57); b(3, 0x49, 0x89, 0xcf);   /* push the callee's; mov r15, rcx */
    for (int k = 0; k < 4; k++) { b(4, 0x41, 0x0f, 0x10, 0x87 | k << 3); d32(144 + 16 * (u32)k); }
    for (int k = 0; k < 13; k++) slot(0, used[k]);
    b(3, 0x41, 0xff, 0xb7); d32(128); b(1, 0x9d); g_i = p;                                                                        /* push [r15+128]; popfq */
}
static void end(void) {
    g_e = p;
    b(1, 0x9c); b(3, 0x41, 0x8f, 0x87); d32(128);                                                                        /* pushfq; pop [r15+128] */
    for (int k = 0; k < 13; k++) slot(1, used[k]);
    for (int k = 0; k < 4; k++) { b(4, 0x41, 0x0f, 0x11, 0x87 | k << 3); d32(144 + 16 * (u32)k); }
    b(8, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c); b(5, 0x5f, 0x5e, 0x5d, 0x5b, 0xc3);
}
static ctx g_t; static u64 g_h; static int g_loud;
static void mix(u64 v) { g_h = (g_h ^ v) * 1099511628211ull; g_h ^= g_h >> 29; }
static void fill(void) { for (int k = 0; k < 16; k++) g_t.r[k] = value(); for (int k = 0; k < 64; k++) g_t.x[k >> 4][k & 15] = (u8)rnd(), g_t.m[k] = (u8)rnd(); g_t.r[14] = (u64)g_t.m + 16; g_t.r[13] = rnd() & 3; g_t.fl = 0x202 | (rnd() & 0x8d5); }
static void go(const char *what, u64 mask) {
    u64 was = g_h, a0 = g_t.r[0], f0 = g_t.fl & 0x8d5; ((void (ABI *)(ctx *))g_c)(&g_t);
    for (int k = 0; k < 13; k++) if (used[k] != 14) mix(g_t.r[used[k]]);
    mix(g_t.fl & mask & 0x8d5); for (int k = 0; k < 8; k++) mix(((u64 *)g_t.x)[k]), mix(((u64 *)g_t.m)[k]);
    if (g_loud) printf("  %s %llx fl %llx r", what, a0 << 12 | f0, g_t.fl & mask & 0x8d5); if (g_loud) { for (int k = 0; k < 13; k++) if (used[k] != 14) printf(" %llx", g_t.r[used[k]]); printf(" i "); for (u8 *q = g_i; q < g_e; q++) printf("%02x", *q); printf(" x %llx %llx m %llx %llx\n", ((u64 *)g_t.x)[0], ((u64 *)g_t.x)[1], ((u64 *)g_t.m)[2], ((u64 *)g_t.m)[3]); }
}
/* an instruction with a ModRM operand: sz 0 to 3; two: 0f before the opcode; the operand is a register or memory */
static const u8 regs[] = {0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12};
static int g_line;
static int R(void) { return regs[rnd() % 11]; }
static void enc_(int pre, int sz, int two, int op, int reg, int rm, int mem, int lock) {
    if (lock) b(1, 0xf0); if (sz == 1) b(1, 0x66); if (pre) b(1, pre);
    int rex = (sz == 3) << 3 | (reg > 7) << 2;
    if (!mem) { rex |= rm > 7; if (rex || (!sz && rnd() & 1)) b(1, 0x40 | rex); if (two) b(1, 0x0f); if (two > 1) b(1, two == 2 ? 0x38 : 0x3a); b(2, op, 0xc0 | (reg & 7) << 3 | (rm & 7)); return; }
    int how = g_line ? 3 : (int)(rnd() % 3); rex |= 1 | (how == 1) << 1; b(1, 0x40 | rex); if (two) b(1, 0x0f); if (two > 1) b(1, two == 2 ? 0x38 : 0x3a); b(1, op);
    if (how == 3) { b(2, 0x46 | (reg & 7) << 3, 16); return; }                                                          /* [r14 + 16], on 16 bytes */
    if (how == 0) b(2, 0x46 | (reg & 7) << 3, 8);                                                                        /* [r14 + 8] */
    else if (how == 1) b(3, 0x44 | (reg & 7) << 3, 0xee, (int)(rnd() & 8) - 8);                                          /* [r14 + r13*8 + 0 or -8] */
    else { b(1, 0x86 | (reg & 7) << 3); d32((u32)-8); }
}
/* the operands are drawn left to right in both builds: a Windows compiler works out arguments from the right */
#define enc(a, b, c, d, e, f, g, h) do { int a_ = (a), b_ = (b), c_ = (c), d_ = (d), e_ = (e), f_ = (f), g_ = (g), h_ = (h); enc_(a_, b_, c_, d_, e_, f_, g_, h_); } while (0)
enum { ALL = 0x8d5, CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048 };
#define EACH(name, n) for (g_h = 14695981039346656037ull, g_loud = g_only && same(g_only, name), i = 0; i < (n) || (printf("%-10s %016llx\n", name, g_h), 0); i++)
static int same(const char *a, const char *c) { while (*a && *a == *c) a++, c++; return *a == *c; }
static const char *g_only;
static int twice(int x) { return x * 2 + 1; }
static void all_ops(void) {
    int i;
    EACH("alu", 6000) { int op = (int)(rnd() & 7), sz = (int)(rnd() & 3), mem = rnd() & 1, f = (int)(rnd() % 3), logic = op == 1 || op == 4 || op == 6; fill(); begin();
        if (f == 2) { int k = (int)(rnd() & 1); enc(0, sz, 0, !sz ? 0x80 : k ? 0x83 : 0x81, op, R(), mem, 0); u64 v = value(); if (!sz || k) b(1, (int)v); else if (sz == 1) b(2, (int)v, (int)(v >> 8)); else d32((u32)v); }
        else enc(0, sz, 0, op << 3 | f << 1 | (sz > 0), R(), R(), mem, f == 0 && mem && op != 7 && rnd() & 1);
        end(); go("alu", logic ? ALL & ~AF : ALL); }
    EACH("alu_acc", 1500) { int op = (int)(rnd() & 7), sz = (int)(rnd() & 3); fill(); begin(); if (sz == 1) b(1, 0x66); if (sz == 3) b(1, 0x48); b(1, op << 3 | 4 | (sz > 0)); u64 v = value(); if (!sz) b(1, (int)v); else if (sz == 1) b(2, (int)v, (int)(v >> 8)); else d32((u32)v); end(); go("acc", op == 1 || op == 4 || op == 6 ? ALL & ~AF : ALL); }
    EACH("mov", 3000) { int sz = (int)(rnd() & 3), mem = rnd() & 1; fill(); begin(); switch (rnd() % 4) { case 0: enc(0, sz, 0, 0x88 | (sz > 0), R(), R(), mem, 0); break; case 1: enc(0, sz, 0, 0x8a | (sz > 0), R(), R(), mem, 0); break;
        case 2: enc(0, sz, 0, 0xc6 | (sz > 0), 0, R(), mem, 0); if (!sz) b(1, 0x9c); else if (sz == 1) b(2, 0x34, 0x92); else d32(0x89abcdefu); break; default: enc(0, 2 + (int)(rnd() & 1), 0, 0x8d, R(), 0, 1, 0); g_t.r[14] = value(); }
        end(); go("mov", ALL); }
    EACH("extend", 2000) { static const u8 o[] = {0xb6, 0xb7, 0xbe, 0xbf}; int k = (int)(rnd() % 5); fill(); begin(); if (k < 4) enc(0, 1 + (int)(rnd() % 3), 1, o[k], R(), R(), rnd() & 1, 0); else enc(0, 3, 0, 0x63, R(), R(), rnd() & 1, 0); end(); go("ext", ALL); }
    EACH("unary", 3000) { int sz = (int)(rnd() & 3), k = (int)(rnd() & 3), mem = rnd() & 1; fill(); begin(); enc(0, sz, 0, (k < 2 ? 0xfe : 0xf6) | (sz > 0), k, R(), mem, mem && rnd() & 1); end(); go("un", ALL); }
    EACH("mul", 3000) { int sz = (int)(rnd() & 3); fill(); begin(); if (rnd() & 1) enc(0, sz, 0, 0xf6 | (sz > 0), 4 + (int)(rnd() & 1), R(), rnd() & 1, 0); else { if (!sz) sz = 2; int k = (int)(rnd() % 3); if (!k) enc(0, sz, 1, 0xaf, R(), R(), rnd() & 1, 0); else { enc(0, sz, 0, k == 1 ? 0x6b : 0x69, R(), R(), rnd() & 1, 0); u64 v = value(); if (k == 1) b(1, (int)v); else if (sz == 1) b(2, (int)v, (int)(v >> 8)); else d32((u32)v); } } end(); go("mul", CF | OF); }
    EACH("div", 3000) { int sz = (int)(rnd() & 3), g = 6 + (int)(rnd() & 1); u64 m = sz == 3 ? ~0ull : (1ull << (8 << sz)) - 1, d; fill(); d = (value() & m >> 1) | 1; g_t.r[3] = d;   /* a quotient that fits: the high half is the sign, or zero */
        u64 lo = g_t.r[0] & m; if (!sz) { g_t.r[0] = lo & 0x7f; } else g_t.r[2] = g == 7 && lo >> ((8 << sz) - 1) ? ~0ull : 0; begin(); enc(0, sz, 0, 0xf6 | (sz > 0), g, 3, 0, 0); end(); go("div", 0); }
    EACH("shift", 6000) { int sz = (int)(rnd() & 3), g = (int)(rnd() % 6), how = (int)(rnd() % 3), n = (int)(rnd() & 63); if (g >= 2) g += 2; if (g == 6) g = 4; fill(); int bits = 8 << sz, k = how == 1 ? 1 : n & (sz == 3 ? 63 : 31); if (g >= 4 && k >= bits) k = n = bits - 1; g_t.r[1] = (g_t.r[1] & ~0xffull) | (u64)n;
        begin(); enc(0, sz, 0, (how == 0 ? 0xc0 : how == 1 ? 0xd0 : 0xd2) | (sz > 0), g, R(), rnd() & 1, 0); if (!how) b(1, n); end(); go("sh", (k == 1 ? ALL : ALL & ~OF) & (k && g >= 4 ? ~AF : ~0)); }
    EACH("shld", 2000) { int sz = 1 + (int)(rnd() % 3), n = (int)(rnd() % (8 << sz)) & (sz == 3 ? 63 : 31), cl = (int)(rnd() & 1); if (sz == 1) n &= 15; fill(); g_t.r[1] = (g_t.r[1] & ~0xffull) | (u64)n; begin(); enc(0, sz, 1, (rnd() & 1 ? 0xa4 : 0xac) | cl, R(), R(), rnd() & 1, 0); if (!cl) b(1, n); end(); go("shd", n == 0 ? ALL : n == 1 ? ALL & ~AF : ALL & ~AF & ~OF); }
    EACH("bits", 3000) { int sz = 1 + (int)(rnd() % 3), k = (int)(rnd() & 3), mem = rnd() & 1, r = R(); fill(); begin(); if (rnd() & 1) { enc(0, sz, 1, 0xba, 4 + k, R(), mem, 0); b(1, (int)rnd()); } else { if (mem) { r = 3; g_t.r[3] = rnd() & 31; } enc(0, sz, 1, 0xa3 | k << 3, r, R(), mem, 0); } end(); go("bt", CF); }
    EACH("scan", 2000) { int sz = 1 + (int)(rnd() % 3); fill(); int r = R(); if (!(g_t.r[r] & (sz == 1 ? 0xffff : sz == 2 ? 0xffffffffu : ~0ull))) g_t.r[r] = 5; begin(); enc(0, sz, 1, 0xbc | (int)(rnd() & 1), R(), r, 0, 0); end(); go("bsf", ZF); }
    /* cmpxchg: only the zero flag. The manual compares the accumulator with the operand; Rosetta sets the other flags the
       other way round. Rosetta also widens the sign in a movsxd without REX.W, which the manual calls a plain 32-bit move */
    EACH("exchange", 3000) { int sz = (int)(rnd() & 3), k = (int)(rnd() % 3), mem = rnd() & 1, r = R(), q = R(); fill(); if (k == 1 && rnd() & 1) memcpy(g_t.m + 24, &g_t.r[0], 8), memcpy(g_t.m + 8, &g_t.r[0], 8);
        begin(); enc(0, sz, k > 0, k == 0 ? 0x86 | (sz > 0) : k == 1 ? 0xb0 | (sz > 0) : 0xc0 | (sz > 0), r, q, mem, mem && rnd() & 1); end(); go("xchg", k == 1 ? ZF : ALL); }
    EACH("cond", 6000) { int cc = (int)(rnd() & 15), k = (int)(rnd() % 4), sz = (int)(rnd() & 3), s = (int)(rnd() % 4); fill(); begin();
        if (s) enc(0, sz, 0, (s == 1 ? 0x38 : s == 2 ? 0x84 : 0x00) | (sz > 0), R(), R(), 0, 0);                         /* cmp, test, add, or the flags as they came */
        if (k == 0) enc(0, 0, 1, 0x90 | cc, 0, R(), rnd() & 1, 0); else if (k == 1) enc(0, 1 + (int)(rnd() % 3), 1, 0x40 | cc, R(), R(), rnd() & 1, 0);
        else if (k == 2) { b(2, 0x70 | cc, 3); b(3, 0x48, 0xff, 0xc3); } else { b(2, 0x0f, 0x80 | cc); d32(3); b(3, 0x48, 0xff, 0xc6); }
        end(); go("cc", s == 2 || k > 1 ? ALL & ~AF : ALL); }
    EACH("flags", 500) { static const u8 o[] = {0xf5, 0xf8, 0xf9}; fill(); begin(); b(1, o[rnd() % 3]); end(); go("fl", ALL); }
    EACH("widen", 500) { fill(); begin(); int s = (int)(rnd() % 3); if (s == 1) b(1, 0x66); if (s == 2) b(1, 0x48); b(1, 0x98 | (int)(rnd() & 1)); end(); go("cwd", ALL); }
    EACH("swap", 500) { fill(); begin(); int r = R(); b(3, 0x40 | (int)(rnd() & 1) << 3 | (r > 7), 0x0f, 0xc8 | (r & 7)); end(); go("bswap", ALL); }
    EACH("string", 1000) { int sz = (int)(rnd() & 3); fill(); g_t.r[6] = (u64)g_t.m; g_t.r[7] = (u64)g_t.m + (rnd() & 7) + 8; g_t.r[1] = rnd() & 3; begin(); if (rnd() & 1) b(1, 0xf3); if (sz == 1) b(1, 0x66); if (sz == 3) b(1, 0x48); b(1, (rnd() & 1 ? 0xa4 : 0xaa) | (sz > 0)); b(3, 0x4c, 0x29, 0xf7); b(3, 0x4c, 0x29, 0xf6); end(); g_t.r[14] = (u64)g_t.m; go("str", 0); }
    EACH("sse_move", 3000) { static const u8 o[][2] = {{0, 0x10}, {0xf3, 0x10}, {0xf2, 0x10}, {0, 0x11}, {0xf3, 0x11}, {0xf2, 0x11}, {0x66, 0x6e}, {0x66, 0x7e}, {0xf3, 0x7e}, {0x66, 0xd6}, {0x66, 0xef}, {0, 0x57}, {0, 0x54}, {0xf3, 0x6f}, {0xf3, 0x7f}}; int k = (int)(rnd() % 15), gp = k == 6 || k == 7, sse_only = k == 10 || k == 11 || k == 12; fill(); begin(); enc(o[k][0], gp && rnd() & 1 ? 3 : 2, 1, o[k][1], (int)(rnd() & 3), gp ? R() : (int)(rnd() & 3), !sse_only && rnd() & 1, 0); end(); go("sse", ALL); }
    EACH("sse_math", 4000) { static const u8 o[] = {0x58, 0x59, 0x5c, 0x5e, 0x51}, pre[] = {0, 0xf3, 0xf2, 0x66}; int k = (int)(rnd() & 3); fill();
        for (int e = 0; e < 16; e++) { float v = (float)(int)(rnd() % 2000) / 7 + 1; if (k == 0 || k == 1) memcpy(g_t.x[e >> 2] + 4 * (e & 3), &v, 4); } for (int e = 0; e < 8; e++) { double v = (double)(int)(rnd() % 2000) / 7 + 1; if (k > 1) memcpy(g_t.x[e >> 1] + 8 * (e & 1), &v, 8); }
        begin(); enc(pre[k], 2, 1, o[rnd() % 5], (int)(rnd() & 3), (int)(rnd() & 3), 0, 0); end(); go("math", ALL); }
    EACH("packed", 12000) { static const u8 o[] = {0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x74, 0x75, 0x76, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0x14, 0x15, 0x55, 0x56};
        int k = (int)(rnd() % sizeof o); u64 v = value(); fill(); if ((o[k] & 0xc) == 0 && o[k] > 0xd0) for (int e = 0; e < 4; e++) { u64 t = rnd() % 70; memcpy(g_t.x[e], &t, 8); } if (rnd() & 1) memcpy(g_t.x[1], g_t.x[0], 8), memcpy(g_t.m + 32, g_t.x[2], 8); (void)v;
        begin(); g_line = 1; enc(0x66, 2, 1, o[k], (int)(rnd() & 3), (int)(rnd() & 3), rnd() & 1, 0); g_line = 0; end(); go("packed", ALL); }
    EACH("shuffle", 6000) { static const u8 o[][3] = {{0x66, 1, 0x70}, {0xf2, 1, 0x70}, {0xf3, 1, 0x70}, {0, 1, 0xc6}, {0x66, 1, 0xc6}, {0x66, 3, 0x0c}, {0x66, 3, 0x0d}, {0x66, 3, 0x0e}, {0x66, 3, 0x0f}, {0x66, 3, 0x21}, {0x66, 1, 0x71}, {0x66, 1, 0x72}, {0x66, 1, 0x73}, {0x66, 1, 0xc4}, {0x66, 1, 0xc5}, {0x66, 3, 0x14}, {0x66, 3, 0x15}, {0x66, 3, 0x16}, {0x66, 3, 0x17}, {0x66, 3, 0x20}, {0x66, 3, 0x22}, {0x66, 1, 0xd7}, {0x66, 1, 0x50}, {0, 1, 0x50}, {0, 1, 0x12}, {0, 1, 0x16}, {0xf3, 1, 0x12}, {0xf3, 1, 0x16}, {0xf2, 1, 0x12}};
        int k = (int)(rnd() % 29), sh = k >= 10 && k < 13, in = k == 13 || k == 19 || k == 20, out = k >= 15 && k < 19, pick = k == 14 || k == 21 || k == 22 || k == 23; static const u8 gs[] = {2, 4, 6, 2, 6, 3, 7}; fill(); begin();
        g_line = 1; enc(o[k][0], k == 17 || k == 20 ? 2 + (int)(rnd() & 1) : 2, o[k][1], o[k][2], sh ? gs[k == 12 ? 3 + rnd() % 4 : rnd() % 3] : pick ? R() : (int)(rnd() & 3), in || out ? R() : (int)(rnd() & 3), !sh && !pick && k < 24 && k != 9 && rnd() & 1, 0); g_line = 0; if (k < 21) b(1, (int)(sh ? rnd() % 70 : rnd())); end(); go("shuffle", ALL); }
    /* ptest: the manual clears the flags other than zero and carry; Rosetta leaves them */
    EACH("sse4", 8000) { static const u8 o[] = {0x00, 0x01, 0x02, 0x04, 0x05, 0x06, 0x0b, 0x10, 0x14, 0x15, 0x17, 0x1c, 0x1d, 0x1e, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2b, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40};
        fill(); if (rnd() & 1) memcpy(g_t.x[1], g_t.x[0], 8), memcpy(g_t.x[2], g_t.x[3], 16); int n = (int)(rnd() % sizeof o); begin(); g_line = 1; enc(0x66, 2, 2, o[n], (int)(rnd() & 3), (int)(rnd() & 3), rnd() & 1, 0); g_line = 0; end(); go("sse4", o[n] == 0x17 ? ZF | CF : ALL); }
    EACH("compare", 6000) { static const u8 pre[] = {0, 0xf3, 0xf2, 0x66}, o[] = {0x5d, 0x5f, 0xc2, 0xc2}; int k = (int)(rnd() & 3), w = (int)(rnd() & 3); fill();
        for (int e = 0; e < 16; e++) { static const float t[] = {0, -0.0f, 1, -1, 2.5f, 1e30f, -3}; u32 v; float f = t[rnd() % 7]; memcpy(&v, &f, 4); if (!(rnd() & 7)) v = 0x7fc00000 | (u32)(rnd() & 0x800fffff); if (k < 2) memcpy(g_t.x[e >> 2] + 4 * (e & 3), &v, 4); }
        for (int e = 0; e < 8; e++) { static const double t[] = {0, -0.0, 1, -1, 2.5, 1e300, -3}; u64 v; double f = t[rnd() % 7]; memcpy(&v, &f, 8); if (!(rnd() & 7)) v = 0x7ff8000000000000ull | (rnd() & 0x800fffffffffffffull); if (k > 1) memcpy(g_t.x[e >> 1] + 8 * (e & 1), &v, 8); }
        begin(); enc(pre[k], 2, 1, o[w], (int)(rnd() & 3), (int)(rnd() & 3), 0, 0); if (w > 1) b(1, (int)(rnd() & 7)); end(); go("cmp", ALL); }
    EACH("round", 4000) { int k = (int)(rnd() % 14); static const u8 o[][3] = {{0x66, 3, 0x08}, {0x66, 3, 0x09}, {0x66, 3, 0x0a}, {0x66, 3, 0x0b}, {0, 1, 0x5b}, {0x66, 1, 0x5b}, {0xf3, 1, 0x5b}, {0x66, 1, 0xe6}, {0xf2, 1, 0xe6}, {0xf3, 1, 0xe6}, {0, 1, 0x5a}, {0x66, 1, 0x5a}, {0xf2, 1, 0x7c}, {0x66, 3, 0x40}};
        int dbl = k == 1 || k == 3 || k == 7 || k == 8 || k == 11; fill(); if (k != 4 && k != 9) { for (int e = 0; e < 16; e++) { float v = (float)(int)((int)(rnd() % 4000) - 2000) / 8; if (!(rnd() & 15)) v *= 1e12f; if (!dbl) memcpy(g_t.x[e >> 2] + 4 * (e & 3), &v, 4); } for (int e = 0; e < 8; e++) { double v = (double)(int)((int)(rnd() % 4000) - 2000) / 8; if (!(rnd() & 15)) v *= 1e12; if (dbl) memcpy(g_t.x[e >> 1] + 8 * (e & 1), &v, 8); } }
        begin(); enc(o[k][0], 2, o[k][1], o[k][2], (int)(rnd() & 3), (int)(rnd() & 3), 0, 0); if (o[k][1] == 3) b(1, (int)(k == 13 ? rnd() : rnd() & 7)); end(); go("round", ALL); }
    EACH("carry", 2000) { int sz = (int)(rnd() & 3), n = (int)(rnd() & 63), how = (int)(rnd() % 3); if (sz < 2 && n % 32 >= (8 << sz)) n = 3; int k = how == 1 ? 1 : n & (sz == 3 ? 63 : 31); fill(); g_t.r[1] = (g_t.r[1] & ~0xffull) | (u64)n; begin(); enc(0, sz, 0, (how == 0 ? 0xc0 : how == 1 ? 0xd0 : 0xd2) | (sz > 0), 2 + (int)(rnd() & 1), R(), rnd() & 1, 0); if (!how) b(1, n); end(); go("rc", k <= 1 ? ALL : ALL & ~OF); }
    EACH("search", 2000) { int sz = (int)(rnd() & 3), k = (int)(rnd() % 3); static const u8 o[] = {0xa6, 0xac, 0xae}; fill(); for (int e = 0; e < 64; e++) g_t.m[e] = (u8)(rnd() % 5 ? 7 : 9); g_t.r[0] = 0x0707070707070707ull; g_t.r[1] = rnd() % 4; begin(); b(6, 0x4c, 0x89, 0xf6, 0x4c, 0x89, 0xf7); b(4, 0x48, 0x83, 0xc7, 8); b(2, 0x39, 0xc0);   /* rsi = r14; rdi = r14 + 8 */
        if (rnd() & 3) b(1, 0xf2 | (int)(rnd() & 1)); if (sz == 1) b(1, 0x66); if (sz == 3) b(1, 0x48); b(1, o[k] | (sz > 0)); b(3, 0x9c, 0x5b, 0x90); b(3, 0x4c, 0x29, 0xf7); b(3, 0x4c, 0x29, 0xf6); b(4, 0x48, 0x81, 0xe3, 0xd5); b(3, 8, 0, 0); end(); go("search", 0); }
    EACH("count", 500) { fill(); begin(); enc(0xf3, 2 + (int)(rnd() & 1), 1, 0xb8, R(), R(), rnd() & 1, 0); end(); go("popcnt", ALL); }
    EACH("sse_cvt", 3000) { int dbl = (int)(rnd() & 1), k = (int)(rnd() % 5); fill(); for (int e = 0; e < 4; e++) { double v = (double)(i64)value() / (rnd() & 1 ? 3 : 1e6); float f = (float)v; if (dbl) memcpy(g_t.x[e], &v, 8); else memcpy(g_t.x[e], &f, 4); }
        begin(); int x = (int)(rnd() & 3), y = (int)(rnd() & 3), w = 2 + (int)(rnd() & 1), pr = dbl ? 0xf2 : 0xf3; if (k == 0) enc(pr, w, 1, 0x2a, x, R(), 0, 0); else if (k == 1) enc(pr, w, 1, 0x2c, R(), y, 0, 0); else if (k == 2) enc(pr, w, 1, 0x2d, R(), y, 0, 0); else if (k == 3) enc(dbl ? 0x66 : 0, 2, 1, 0x2e + (int)(rnd() & 1), x, y, 0, 0); else enc(pr, 2, 1, 0x5a, x, y, 0, 0); end(); go("cvt", ALL); }
    /* runs of them: what one leaves in registers and flags is what the next finds. Nothing here reads a flag the manual leaves undefined */
    EACH("runs", 5000) { fill(); begin(); for (int n = 3 + (int)(rnd() % 22); n--;) { int sz = (int)(rnd() & 3), mem = !(rnd() & 3), k = (int)(rnd() % 14), op = (int)(rnd() & 7), cc = (int)(rnd() & 15); u8 *at = 0;
            if (cc == 10 || cc == 11 || !(rnd() & 3)) { b(2, 0x70 | cc, 0); at = p; }                                    /* over the next one */
            switch (k) {
            case 0: case 1: case 2: enc(0, sz, 0, op << 3 | (int)(rnd() & 1) << 1 | (sz > 0), R(), R(), mem, 0); break;
            case 3: enc(0, sz, 0, sz ? 0x83 : 0x80, op, R(), mem, 0); b(1, (int)value()); break;
            case 4: enc(0, sz, 0, 0xfe | (sz > 0), (int)(rnd() & 1), R(), mem, 0); break;
            case 5: enc(0, sz, 0, 0xf6 | (sz > 0), 2 + (int)(rnd() & 1), R(), mem, 0); break;
            case 6: enc(0, sz, 0, (rnd() & 1 ? 0x88 : 0x8a) | (sz > 0), R(), R(), mem, 0); break;
            case 7: { static const u8 o[] = {0xb6, 0xb7, 0xbe, 0xbf}; int w = (int)(rnd() & 3); enc(0, 1 + (int)(rnd() % 3), 1, o[w], R(), R(), mem, 0); break; }
            case 8: { int r = R(), wide = (int)(rnd() & 1); b(5, 0x40 | wide << 3 | (r > 7) << 2, 0x8d, 0x44 | (r & 7) << 3, 0x88, (int)value()); break; }     /* lea r, [rax + rcx*4 + n] */
            case 9: enc(0, 0, 1, 0x90 | cc, 0, R(), mem, 0); break;
            case 10: enc(0, 1 + (int)(rnd() % 3), 1, 0x40 | cc, R(), R(), mem, 0); break;
            case 11: enc(0, sz, 0, 0xc0 | (sz > 0), op < 4 ? 4 : op < 6 ? 5 : 7, R(), mem, 0); b(1, 1 + (int)(rnd() % 7)); enc(0, sz, 0, 0x84 | (sz > 0), R(), R(), 0, 0); break;
            case 12: enc(0, sz < 2 ? 2 : sz, 1, 0xaf, R(), R(), mem, 0); enc(0, sz, 0, 0x38 | (sz > 0), R(), R(), 0, 0); break;
            default: { int r = R(), q = R(); if (r > 7) b(1, 0x41); b(1, 0x50 | (r & 7)); if (q > 7) b(1, 0x41); b(1, 0x58 | (q & 7)); } }
            if (at) at[-1] = (u8)(p - at); }
        b(2, 0x39, 0xc0); end(); go("runs", ALL); }
}
typedef u64 (ABI *fn1)(u64);
/* an error in made code reaches the program's own handler, with its code and the address it touched */
#ifdef HOST
static u32 caught(u64 x, u32 want) { (void)x; return want; }
static u64 mended(u64 x) { (void)x; printf("at         +8 rax 5 rdx 9 rsp 8\n"); return 47; }
static int rewrite(void *f, const u8 *with, u32 n) { (void)f; (void)with; (void)n; return 1; }
#else
unsigned long _exception_code(void);
__attribute__((noinline)) static u32 caught(u64 x, u32 want) { (void)want; __try { ((fn1)g_c)(x); return 0; } __except (1) { return _exception_code(); } }
typedef struct { u8 before[120]; u64 r[17]; } context;                    /* rax rcx rdx rbx rsp rbp rsi rdi r8 to r15 rip */
void *_exception_info(void);
static u64 g_good = 42, g_sp;
static int mend(void **e) { context *c = e[1]; printf("at         +%llu rax %llu rdx %llu rsp %llu\n", c->r[16] - (u64)g_c, c->r[0], c->r[2], (g_sp = c->r[4]) & 15); c->r[1] = (u64)&g_good; return -1; }
__attribute__((noinline)) static u64 mended(u64 x) { __try { return ((fn1)g_c)(x); } __except (mend(_exception_info())) { return 0; } }
static int rewrite(void *f, const u8 *with, u32 n) { u32 old; if (!VirtualProtect(f, n, 0x40, &old)) return 0; for (u32 k = 0; k < n; k++) ((volatile u8 *)f)[k] = with[k]; return VirtualProtect(f, n, 0x20, &old); }
#endif
/* a function of the program's own file, which it changes while it runs: 3 x + 1, in instructions of a known length */
#ifdef HOST
static int g_mode; static u64 plain(u64 x) { return g_mode == 1 ? 77 : g_mode == 2 ? 3 * x + 1 + 1000 : 3 * x + 1; }
#define MODE(m) g_mode = m
#else
__attribute__((naked, noinline)) static u64 plain(u64 x) { __asm__("leaq (%rcx,%rcx,2), %rax\n .byte 0x0f,0x1f,0x40,0,0x0f,0x1f,0x40,0\n incq %rax\n retq"); }
#define MODE(m) ((void)0)
#endif
static void own(void) {
    fn1 volatile f = (fn1)plain; u8 was[16]; u8 with[16] = {0xb8, 77, 0, 0, 0, 0xc3};
#ifdef HOST
    f = 0;
#define AT(x) plain(x)
#else
#define AT(x) f(x)
#endif
    memcpy(was, (void *)plain, 16); printf("own file   %llu %llu\n", plain(5), AT(5));
    printf("rewritten  %d", rewrite((void *)plain, with, 6)); MODE(1); printf(" %llu %llu\n", plain(5), AT(5));                       /* mov eax, 77; ret */
    printf("restored   %d", rewrite((void *)plain, was, 6)); MODE(0); printf(" %llu %llu\n", plain(5), AT(5));
    /* a hook: the function jumps to made code, which does what was there, goes on inside the function, and changes its answer */
    u8 *hook = g_c + 1024, *rest = g_c + 1100; p = rest; memcpy(p, was, 12); p += 12; b(6, 0xff, 0x25, 0, 0, 0, 0); d64((u64)plain + 12);
    p = hook; b(4, 0x48, 0x83, 0xec, 0x28); b(1, 0xe8); d32((u32)(rest - (p + 4))); b(6, 0x48, 0x05, 0xe8, 3, 0, 0); b(5, 0x48, 0x83, 0xc4, 0x28, 0xc3);
    with[0] = 0x48; with[1] = 0xb8; memcpy(with + 2, &hook, 8); with[10] = 0xff; with[11] = 0xe0;                       /* mov rax, hook; jmp rax */
    printf("hooked     %d ", rewrite((void *)plain, with, 12));
    MODE(2); printf("%llu %llu\n", plain(5), AT(6));
    rewrite((void *)plain, was, 12); MODE(0); printf("unhooked   %llu %llu\n", plain(5), AT(5));
}
static void errors(void) {
    p = g_c; b(4, 0x48, 0x8b, 0x41, 8); b(1, 0xc3); printf("read       %x\n", caught(16, 0xc0000005u));                      /* mov rax, [rcx+8] */
    p = g_c; b(3, 0xc6, 0x01, 1); b(1, 0xc3); printf("write      %x\n", caught(16, 0xc0000005u));                             /* mov byte [rcx], 1 */
    p = g_c; b(2, 0x31, 0xd2); b(3, 0x48, 0xf7, 0xf1); b(1, 0xc3); printf("divide     %x\n", caught(0, 0xc0000094u));         /* xor edx, edx; div rcx */
    p = g_c; b(4, 0x48, 0x8d, 0x41, 1); b(1, 0xc3); printf("goes on    %llu\n", ((fn1)g_c)(1));
    /* the handler sees the registers as they were at the instruction, mends one and goes on: mov eax, 5; lea edx, [rax+4]; add rax, [rcx]; ret */
    p = g_c; b(5, 0xb8, 5, 0, 0, 0); b(3, 0x8d, 0x50, 4); b(3, 0x48, 0x03, 0x01); b(1, 0xc3); printf("mended     %llu\n", mended(16));
}
static u64 ABI back(u64 x) { return x + (u64)twice((int)(x & 255)); }
/* threads that write code of their own again and again, and all run one loop between */
static THREAD worker(void *v) {
    u64 *job = v, sum = 0; u8 *c = g_c + 8192 + 4096 * job[0];
    for (u32 n = 0; n < 6000; n++) {
        u8 f[] = {0xb8, 0, 0, 0, 0, 0x48, 0x01, 0xc8, 0x48, 0x6b, 0xc0, (u8)(n & 63), 0xc3}; u32 v = n * 7919 + (u32)job[0]; memcpy(f + 1, &v, 4);     /* mov eax, v; add rax, rcx; imul rax, rax, n; ret */
        u8 *at = c + 16 * (n % 200); memcpy(at, f, sizeof f); sum = sum * 31 + ((fn1)at)(n);
        if (!(n % 100)) sum += ((fn1)(g_c + 2048))(500);
    }
    job[1] = sum; return 0;
}
static void threads(void) {
    u64 job[6][2]; void *a[6]; for (int k = 0; k < 6; k++) job[k][0] = (u64)k, a[k] = job[k];
    p = g_c + 2048; b(2, 0x31, 0xc0); b(3, 0x48, 0x01, 0xc8); b(3, 0x48, 0xff, 0xc9); b(2, 0x75, 0xf8); b(1, 0xc3);              /* xor eax, eax; L: add rax, rcx; dec rcx; jne L; ret */
    at_once(worker, a, 6); printf("threads   "); for (int k = 0; k < 6; k++) printf(" %llx", job[k][1]); printf("\n");
}
int main_(void) {
    g_c = code_memory(65536);
    if (!g_c) { printf("no code memory\n"); return 1; }
    p = g_c; b(4, 0x48, 0x8d, 0x41, 0x05); b(1, 0xc3); printf("made       %llu\n", ((fn1)g_c)(37));                         /* lea rax, [rcx+5]; ret */
    g_c[3] = 100; printf("changed    %llu\n", ((fn1)g_c)(37)); g_c[3] = 5; printf("put back   %llu\n", ((fn1)g_c)(37));
    /* a function that changes an instruction of its own a little further on: mov byte [rip+3], 9; jmp +0; mov eax, 1; ret */
    p = g_c + 256; b(7, 0xc6, 0x05, 3, 0, 0, 0, 9); b(2, 0xeb, 0); b(5, 0xb8, 1, 0, 0, 0); b(1, 0xc3); printf("own code   %llu\n", ((fn1)(g_c + 256))(0));
    /* made code that calls the program's own function: push rbx; sub rsp, 32; mov ebx, 1000; L: mov rcx, rax..; call [..] */
    p = g_c + 512; b(1, 0x53); b(4, 0x48, 0x83, 0xec, 0x20); b(5, 0xbb, 0xe8, 3, 0, 0); b(2, 0x48, 0xb8); d64((u64)back); b(3, 0xff, 0xd0, 0x90); b(3, 0x48, 0x89, 0xc1); b(2, 0xff, 0xcb); b(2, 0x75, 0xec); b(4, 0x48, 0x83, 0xc4, 0x20); b(2, 0x5b, 0xc3);
    printf("calls out  %llu\n", ((fn1)(g_c + 512))(7));
    u8 *s = split_memory(4096); p = s; b(3, 0x48, 0x89, 0xc8); b(4, 0x48, 0x6b, 0xc0, 11); b(1, 0xc3); seal(s, 4096); printf("sealed     %llu\n", ((fn1)s)(6));
    /* speed: a loop of six instructions. xor eax,eax; L: add rax,rcx; mov rdx,rax; and edx,255; xor rax,rdx; dec rcx; jne L; ret */
    p = g_c; b(2, 0x31, 0xc0); b(3, 0x48, 0x01, 0xc8); b(3, 0x48, 0x89, 0xc2); b(6, 0x81, 0xe2, 255, 0, 0, 0); b(3, 0x48, 0x31, 0xd0); b(4, 0x48, 0x83, 0xe9, 1); b(2, 0x75, 0xeb); b(1, 0xc3);
    u32 t = now(); u64 r = ((fn1)g_c)(3000000); t = now() - t; printf("loop       %llu\n", r); printf("#time %u ms for 18 million instructions\n", t);
    memcpy(g_c + 515 + 3, "\x40\x42\x0f", 3); t = now(); r = ((fn1)(g_c + 512))(7); t = now() - t; printf("calls      %llu\n", r); printf("#time %u ms for a million calls out and back\n", t);
    errors(); own(); threads(); all_ops();
    return 0;
}
#ifdef HOST
int main(int argc, char **argv) { if (argc > 1) g_only = argv[1]; return main_(); }
#else
__declspec(dllimport) u32 __stdcall GetEnvironmentVariableA(const char *, char *, u32);
int _fltused = 0;
void mainCRTStartup(void) { static char o[32]; if (GetEnvironmentVariableA("JIT_ONLY", o, sizeof o)) g_only = o; ExitProcess((u32)main_()); }
#endif
