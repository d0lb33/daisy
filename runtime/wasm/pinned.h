/* pinned.h for WebAssembly: how one block of a Windows program hands over to the next in a browser.

   WebAssembly has no registers to pin and no way to name one, but it has as many locals as a function likes, calls and
   returns of its own, and (since 2023) tail calls. So the registers are locals inside a function and go through cpu_t from
   one to the next: a register nothing changed is not stored, since c is restrict and the compiler sees both ends. A call of
   the program is a call, and a block's result is the address its return goes to, as in runtime/arm64/pinned.h, whose
   names these are: pe2mac/lift_a64.py writes the same C for both.

   Guest memory is the module's own memory, so a guest address is a pointer as it stands (runtime/pe2.h). */
#pragma once
typedef uint8_t a64_v __attribute__((vector_size(16)));
#define A64_BLOCK
#define A64_GPRS(X) X(eax, 0) X(ecx, 1) X(edx, 2) X(ebx, 3) X(esp, 4) X(ebp, 5) X(esi, 6) X(edi, 7)
#define A64_XMMS(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7)
#define A64_FN A64_BLOCK uint32_t
#define A64_PARAMS cpu_t *restrict c
#define A64_GLOAD(n, k) greg_t n = c->r[k];
#define A64_XLOAD(k) xmm_t a64x##k = c->x[k];
#define A64_LOCALS A64_GPRS(A64_GLOAD) A64_XMMS(A64_XLOAD) greg_t fres = c->fres, fa = c->fa, fb = c->fb; uint32_t fop = c->fop, fcf = c->fcf; \
    uint8_t *const M = 0; (void)M;
#define A64_GSYNC(n, k) c->r[k] = n;
#define A64_XSYNC(k) c->x[k] = a64x##k;
#define A64_RSYNC A64_GPRS(A64_GSYNC) A64_XMMS(A64_XSYNC)
#define A64_FSYNC c->fop = fop; c->fres = fres; c->fa = fa; c->fb = fb; c->fcf = fcf;
#define A64_SYNC A64_RSYNC A64_FSYNC
#define A64_GRELOAD(n, k) n = c->r[k];
#define A64_XRELOAD(k) a64x##k = c->x[k];
#define A64_RELOAD A64_GPRS(A64_GRELOAD) A64_XMMS(A64_XRELOAD) fop = c->fop; fres = c->fres; fa = c->fa; fb = c->fb; fcf = c->fcf;
#define A64_ARGS ({ A64_SYNC c; })
#define A64_ARGS_NF ({ A64_RSYNC c; })           /* where nothing reads the flags any more */
/* a register nothing reads any more: it keeps what cpu_t has, so it is not stored */
#define A64_DEAD(n_, h, n) n_ = c->r[h - 21];
#define A64_XDEAD(k, n) a64x##k = c->x[k];
#define A64_HOME(r, h)
#define A64_HOMEW(r, h)
#define A64_XHOME(k)

typedef uint32_t (*a64_blk)(cpu_t *restrict);
uint32_t a64_leave(cpu_t *restrict c);            /* to c->eip, wherever that is (runtime/arm64/glue.c) */
/* where each address of the program leads, for returns and indirect calls: a pair is read and written as one 8-byte word */
#define A64_NWAY 65536
typedef struct { uint32_t a; a64_blk fn; } a64_way;
extern uint64_t a64_ways[A64_NWAY];
#define A64_WAYS uint64_t a64_ways[A64_NWAY] = {0xffffffffu}
static inline uint64_t *a64_way_of(uint32_t a) { return a64_ways + ((a ^ a >> 16) & (A64_NWAY - 1)); }
static inline a64_way a64_way_read(const uint64_t *w) { uint64_t v = *(const volatile uint64_t *)w; return (a64_way){(uint32_t)v, (a64_blk)(uintptr_t)(uint32_t)(v >> 32)}; }
static inline void a64_way_write(uint64_t *w, uint32_t a, a64_blk fn) { *(volatile uint64_t *)w = (uint64_t)(uint32_t)(uintptr_t)fn << 32 | a; }
static inline a64_blk a64_known(uint32_t a) { a64_way w = a64_way_read(a64_way_of(a)); return w.a == a ? w.fn : 0; }

#define A64_RET(to) do { greg_t to_ = (to); A64_RSYNC return to_; } while (0)
#define A64_RET_FLAGS(to, fl) do { greg_t to_ = (to), fl_ = (fl); A64_RSYNC c->fres = fl_; c->fa = c->fb = 0; c->fcf = 0; c->fop = FOP(F_RAW, 2); return to_; } while (0)
#define A64_CALL(fn_) greg_t back_; A64_SYNC back_ = fn_(c); A64_RELOAD
#define A64_CALL_AT(to) greg_t back_, t_ = (to); { a64_way w_ = a64_way_read(a64_way_of(t_)); A64_SYNC \
    if (__builtin_expect(w_.a != t_, 0)) { c->eip = t_; back_ = a64_leave(c); } else back_ = w_.fn(c); } A64_RELOAD
#define A64_CALLED(ARGS, at) if (__builtin_expect(back_ != (at), 0)) { c->eip = back_; MUSTTAIL return a64_leave(ARGS); }
#define A64_JUMP(ARGS, to) do { greg_t t_ = (to); cpu_t *c_ = ARGS; a64_way w_ = a64_way_read(a64_way_of(t_)); \
    if (__builtin_expect(w_.a == t_, 1)) MUSTTAIL return w_.fn(c_); c_->eip = t_; MUSTTAIL return a64_leave(c_); } while (0)
/* into the program and out of it (see runtime/arm64/pinned.h). A program that leaves calls without returning leaves their
   frames on the browser's stack; there is no asking how much of it is left, so they stay until the outermost call ends */
#define A64_DISPATCHER(next, ended, level) A64_WAYS; \
    uint32_t a64_leave(cpu_t *restrict c) { a64_blk f = next(c); if (f) MUSTTAIL return f(c); return c->eip; } \
    void a64_go(cpu_t *c) { do { a64_blk f = next(c); if (f) c->eip = f(c); } while (!ended(c->eip)); }
static inline uint64_t a64_fpcr(void) { return 0; }
static inline void a64_fpmode(uint64_t v) { (void)v; }
#define A64_AH 0ull
