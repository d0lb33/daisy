/* Code a program makes, or changes, while it runs (docs/JIT.md). Experimental and only in builds made with DAISY_JIT=1.

   Everything a program ships is still translated ahead of time. The dispatcher (a64glue.c a64_next) comes here for an
   address no translated block starts at, if the program made that memory executable. Code here goes on until it reaches
   a translated block, a function of ours or the end of a call; the dispatcher takes over again there. No frame of ours
   stays on the stack in between, so exceptions and longjmp see nothing new.

   jit_x86.c takes instructions apart and runs one in C. jit_a64.c makes arm64 code of a run of them, in memory from
   jit_mem.c. Without such memory (an iPhone where no debugger allows it, or W64_JIT=interp) all of them run in C.

   A program may write its code again at any time. A block is used only while the bytes it was made from are still there:
   they are compared on every entry. An older version stays, for a program that switches between a few. */
#ifdef DAISY_JIT
#include "jit.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int a64_has_block(uint64_t a);                   /* a64glue.c: translated ahead of time, and still what is there */
uint64_t a64_block_end(uint64_t a);

/* ---------------------------------------------------------------- which memory holds code
   Pages the program asked to be executable: a bit for each 4 KB, in chunks of 2 MB. For translated pages it asked to be
   writable: how they were before (was), because the translation holds only for those bytes. */
enum { CHUNKS = 8192 };
static struct chunk { _Atomic uint64_t at; _Atomic uint64_t bits[8]; uint8_t **_Atomic was; } g_x[CHUNKS];   /* at: address >> 21, plus one */
static pthread_mutex_t g_xm = PTHREAD_MUTEX_INITIALIZER;
static struct chunk *chunk_of(uint64_t a, int make) {
    uint64_t k = (a >> 21) + 1; uint32_t h = (uint32_t)(k * 0x9e3779b97f4a7c15ull >> 51);
    for (uint32_t n = 0; n < CHUNKS; n++, h = (h + 1) & (CHUNKS - 1)) {
        uint64_t v = g_x[h].at;
        if (v == k) return &g_x[h];
        if (!v) { if (make) g_x[h].at = k; return make ? &g_x[h] : 0; }
    }
    if (make) { fprintf(stderr, "w64: jit: too much executable memory to keep track of\n"); _exit(77); }
    return 0;
}
static void writable(uint64_t a, uint64_t n);
/* the program gave these pages a Windows protection, or freed them (0) */
void w64_jit_memory(uint64_t a, uint64_t n, uint32_t protection) {
    int executable = (protection & 0xf0) != 0; if (!n) return;
    if (protection & 0xcc && w64_mod_at(a)) writable(a, n);
    pthread_mutex_lock(&g_xm);
    for (uint64_t p = a >> 12, e = (a + n - 1) >> 12; p <= e; p++) {
        struct chunk *c = chunk_of(p << 12, executable); if (!c) { p |= 511; continue; }
        uint64_t bit = 1ull << (p & 63); if (executable) c->bits[p >> 6 & 7] |= bit; else c->bits[p >> 6 & 7] &= ~bit;
    }
    pthread_mutex_unlock(&g_xm);
}
int w64_jit_code(uint64_t a) { struct chunk *c = chunk_of(a, 0); return c && c->bits[a >> 18 & 7] >> (a >> 12 & 63) & 1; }
/* the module section an address is in, as its flags in the file */
static uint32_t section(uint64_t a) {
    const w64_mod *m = w64_mod_at(a); if (!m) return 0;
    const uint8_t *b = (const uint8_t *)(uintptr_t)m->base; uint32_t pe = *(const uint32_t *)(b + 0x3c);
    if (pe > 0x1000 || memcmp(b + pe, "PE\0", 4)) return 0;
    uint16_t ns = *(const uint16_t *)(b + pe + 6), oh = *(const uint16_t *)(b + pe + 20); const uint8_t *s = b + pe + 24 + oh; uint64_t r = a - m->base;
    for (int k = 0; k < ns; k++, s += 40) {
        uint32_t vs = *(const uint32_t *)(s + 8), rva = *(const uint32_t *)(s + 12), raw = *(const uint32_t *)(s + 16);
        if (r >= rva && r < (uint64_t)rva + (vs > raw ? vs : raw)) return *(const uint32_t *)(s + 36);
    }
    return 0;
}
enum { EXECUTE = 0x20000000, WRITE = (int)0x80000000 };
static int executable(uint64_t a) { return w64_jit_code(a) || section(a) & EXECUTE; }

/* ---------------------------------------------------------------- translated code the program changes
   Translated blocks start with a look at w64_rewritten (pe2mac/lift_a64.py), and leave for here when their bytes are not
   those they were translated from. */
uint8_t w64_rewritten;
/* the program may write to these pages from now on */
static void writable(uint64_t a, uint64_t n) {
    pthread_mutex_lock(&g_xm);
    for (uint64_t p = a & ~4095ull; p < a + n; p += 4096) {
        if (!(section(p) & EXECUTE)) continue;
        struct chunk *c = chunk_of(p, 1); uint8_t **was = c->was; if (!was && !(was = c->was = calloc(512, sizeof *was))) abort();
        uint8_t **at = &was[p >> 12 & 511]; if (*at) continue;
        uint8_t *copy = malloc(4096); if (!copy) abort();
        memcpy(copy, (const void *)(uintptr_t)p, 4096); __atomic_store_n(at, copy, __ATOMIC_RELEASE); w64_rewritten = 1;
    }
    pthread_mutex_unlock(&g_xm);
}
/* before a module runs: its sections that are both code and writable in the file */
void w64_jit_module(const w64_mod *m) { for (uint64_t p = m->base; p < m->base + m->size; p += 4096) if ((section(p) & (EXECUTE | WRITE)) == (EXECUTE | WRITE)) writable(p, 1); }
int w64_changed(uint64_t a) {
    for (uint64_t end = a64_block_end(a), n; a < end; a += n) {
        n = 4096 - (a & 4095); if (n > end - a) n = end - a;
        struct chunk *c = chunk_of(a, 0); uint8_t **was = c ? c->was : 0, *w = was ? __atomic_load_n(&was[a >> 12 & 511], __ATOMIC_ACQUIRE) : 0;
        if (w && memcmp(w + (a & 4095), (const void *)(uintptr_t)a, n)) return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- blocks
   When the memory for arm64 code is full, everything made so far is dropped and the memory used again (g_full). That waits
   until no thread is inside: the blocks are untied, so each comes back here soon, and what has to run meanwhile runs in C. */
enum { HASH = 1 << 16, VERSIONS = 8 };
static blk *_Atomic g_blk[HASH]; static blk *g_every; static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int g_inside, g_full;
static _Atomic uint64_t g_made, g_again, g_slow, g_emptied;
static void report(void) {
    fprintf(stderr, "w64: jit: %llu blocks made, %llu of them for code written over older code, %llu run in C, %zu KB of arm64 code, emptied %llu times\n", (unsigned long long)g_made,
            (unsigned long long)g_again, (unsigned long long)g_slow, jit_used() >> 10, (unsigned long long)g_emptied);
}
static void enter(void) {
    g_inside++; if (!g_full) return;
    g_inside--; pthread_mutex_lock(&g_m);
    if (g_full && !g_inside) {
        memset((void *)g_blk, 0, sizeof g_blk);
        for (blk *b = g_every, *n; b; b = n) { n = b->every; free((void *)b->at); free(b); }
        g_every = 0; jit_empty(); g_emptied++; g_full = 0;
    }
    g_inside++; pthread_mutex_unlock(&g_m);
}
void jit_leave(void) { g_inside--; }

static int ours(uint64_t a) { return executable(a) && !a64_has_block(a); }
/* the block at pc, from the bytes that are there now; 0: its first instruction is not known */
static blk *make(uint64_t pc) {
    uint8_t src[JIT_LONGEST * 15]; ins t[JIT_LONGEST]; int n = 0; uint64_t a = pc;
    for (;;) {
        if (!jit_decode(a, &t[n])) break;
        memcpy(src + (a - pc), (const void *)(uintptr_t)a, t[n].len); a = t[n].next;
        if (jit_ends(&t[n++]) || n == JIT_LONGEST || !ours(a)) break;
    }
    if (!n) return 0;
    blk *b = calloc(1, sizeof *b + sizeof(ins) * (size_t)n + (a - pc)); if (!b) abort();
    ins *in = (ins *)(b + 1); uint8_t *keep = (uint8_t *)(in + n);
    b->pc = pc; b->n = n; b->bytes = (uint32_t)(a - pc); b->in = in; b->src = keep;
    memcpy(in, t, sizeof(ins) * (size_t)n); memcpy(keep, src, b->bytes);
    /* another thread may have written while this one read: what was taken apart must be what was kept */
    for (int k = 0; k < n; k++) { ins v; const ins *i = &t[k]; if (!jit_decode((uint64_t)(uintptr_t)keep + (i->pc - pc), &v) || v.op != i->op || v.len != i->len || v.imm != i->imm || v.disp != i->disp) { free(b); return make(pc); } }
    if (!g_full && !jit_compile(b) && jit_used()) { g_full = 1; jit_untie(); }
    g_slow += !b->fn; b->every = g_every; g_every = b;
    if (!g_made++) fprintf(stderr, "w64: jit: this program runs code it makes itself: %s\n", b->fn ? "compiled as it comes" : "interpreted (no executable memory)");
    return b;
}
static blk *find(uint64_t pc) {
    uint32_t h = (uint32_t)(pc * 0x9e3779b97f4a7c15ull >> 48); int older = 0;
    for (blk *b = g_blk[h]; b; b = b->next) if (b->pc == pc) { if (!memcmp(b->src, (const void *)(uintptr_t)pc, b->bytes)) return b; older = 1; }
    pthread_mutex_lock(&g_m);
    blk *b = make(pc);
    if (b) {
        g_again += older; b->next = g_blk[h]; g_blk[h] = b; older = 0;
        for (blk *v = b; v->next; v = v->next) if (v->next->pc == pc && ++older == VERSIONS) { v->next = v->next->next; break; }     /* the oldest; a thread may still be in it */
    }
    pthread_mutex_unlock(&g_m); return b;
}
static void start(void) { if (getenv("W64_JITSTAT")) atexit(report); }
/* a64_next found nothing at c->eip. 1: the program went on from there, and c->eip is where it is now */
int w64_jit_run(cpu_t *c) {
    if (!executable(c->eip)) return 0;
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, start);
    a64_fpmode(a64_fpcr() | A64_AH);
    uint32_t *jump = 0; enter();
    do {
        if (g_full) { jit_leave(); enter(); jump = 0; }
        blk *b = find(c->eip); if (!b) jit_stop(c->eip);
        if (b->fn && !g_full) { if (jump) { pthread_mutex_lock(&g_m); if (!g_full) jit_tie(jump, b); pthread_mutex_unlock(&g_m); } jit_way(b); jump = jit_enter(c, b); }
        else { jump = 0; for (int k = 0; k < b->n; k++) jit_step(c, &b->in[k]); }
    } while (ours(c->eip));
    jit_leave(); return 1;
}
#endif
