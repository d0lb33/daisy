/* The registers of a thread that a signal stopped, by the names both systems' kernels give them. */
#pragma once
#include <signal.h>
#ifdef DAISY_NOT_MAC
#include <asm/sigcontext.h>
#define UC_PC(uc) ((uc)->uc_mcontext.pc)
#define UC_X(uc) ((uc)->uc_mcontext.regs)
#define UC_FP(uc) ((uc)->uc_mcontext.regs[29])
#define UC_LR(uc) ((uc)->uc_mcontext.regs[30])
/* what follows the registers: records with a size each */
static inline const struct _aarch64_ctx *uc_part(const ucontext_t *uc, uint32_t magic) {
    const uint8_t *p = (const uint8_t *)uc->uc_mcontext.__reserved, *e = p + sizeof uc->uc_mcontext.__reserved;
    while (p + sizeof(struct _aarch64_ctx) <= e) { const struct _aarch64_ctx *c = (const void *)p; if (c->magic == magic) return c; if (!c->magic || !c->size) break; p += c->size; }
    return 0;
}
static inline uint64_t uc_esr(const ucontext_t *uc) { const struct esr_context *e = (const void *)uc_part(uc, ESR_MAGIC); return e ? e->esr : 0; }
static inline const __uint128_t *uc_v(const ucontext_t *uc) { static const __uint128_t none[32]; const struct fpsimd_context *f = (const void *)uc_part(uc, FPSIMD_MAGIC); return f ? f->vregs : none; }
#define UC_ESR(uc) uc_esr(uc)
#define UC_V(uc) uc_v(uc)
#define A64_C ""                              /* what C names begin with in assembly */
#else
#include <sys/ucontext.h>
#define UC_PC(uc) ((uc)->uc_mcontext->__ss.__pc)
#define UC_X(uc) ((uc)->uc_mcontext->__ss.__x)
#define UC_FP(uc) ((uc)->uc_mcontext->__ss.__fp)
#define UC_LR(uc) ((uc)->uc_mcontext->__ss.__lr)
#define UC_ESR(uc) ((uc)->uc_mcontext->__es.__esr)
#define UC_V(uc) ((uc)->uc_mcontext->__ns.__v)
#define A64_C "_"
#endif
