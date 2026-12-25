/* The parts of the run-time code engine (docs/JIT.md). Only in builds made with DAISY_JIT=1. */
#pragma once
#include "w64.h"
#include <stddef.h>

const w64_mod *w64_mod_at(uint64_t);

/* one x86-64 instruction, taken apart (jit_x86.c) */
typedef struct {
    uint64_t pc, next; int64_t imm, disp;
    uint16_t op;                                 /* 0x100 | the byte after 0f, 0x200 | after 0f 38, 0x300 | after 0f 3a */
    uint8_t len, sz, rex, reg, rm, mem, rip, pre66, rep, lock, gs, fs;   /* sz: 0-3, as in FOP; rep: 0xf2 or 0xf3 */
    int8_t base, index; uint8_t scale;
} ins;
int jit_decode(uint64_t pc, ins *i);             /* 0: not one that is known here */
void jit_step(cpu_t *c, const ins *i);           /* runs it, and leaves c->eip at what comes after it */
__attribute__((noreturn)) void jit_stop(uint64_t pc);
extern __thread const ins *jit_at;               /* the instruction jit_step is on */

/* a run of instructions, and the arm64 code made of it (jit_a64.c) */
enum { JIT_LONGEST = 48 };                       /* instructions in a block */
typedef struct blk {
    struct blk *next, *every; uint64_t pc; uint32_t bytes; int n;
    const uint8_t *src; const ins *in;           /* the bytes it was made from; the instructions */
    const void *fn; const uint16_t *at;          /* 0: jit_step runs it; where each instruction's code starts, in words */
} blk;
static inline int jit_ends(const ins *i) {       /* the program goes on somewhere else after it */
    int op = i->op, g = i->reg & 7;
    return (op >= 0x70 && op < 0x80) || (op >= 0x180 && op < 0x190) || op == 0xc2 || op == 0xc3 || op == 0xe8 || op == 0xe9 || op == 0xeb || (op == 0xff && (g == 2 || g == 4));
}
int jit_compile(blk *b);                         /* fills fn and at. 0: no room, or no executable memory */
void jit_untie(void);                            /* every block leads back to jit_enter's caller again */
void jit_empty(void);                            /* no thread is in any of it: use the memory again */
void jit_leave(void);                            /* this thread leaves by an exception (jit.c) */
uint32_t *jit_enter(cpu_t *c, const blk *b);     /* runs b and the blocks tied to it. The jump that left them, for jit_tie, or 0 */
void jit_tie(uint32_t *jump, const blk *to);
void jit_way(const blk *b);                      /* returns and indirect jumps find b by its address from now on */
size_t jit_used(void);                           /* bytes of it; 0: there is no memory for it */

/* executable memory (jit_mem.c): the address code runs at; it is written at that address plus *alias. 0: there is none */
uint8_t *jit_memory(size_t n, ptrdiff_t *alias);
