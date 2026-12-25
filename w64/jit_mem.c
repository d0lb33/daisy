/* Executable memory for w64/jit_a64.c, the same on every system: one piece of memory seen at two addresses, one that
   runs and one that is written. No page is ever both, and a thread can add code while others run theirs.

   macOS and the iOS simulator give it to any program (with the hardened runtime, only with the entitlement
   com.apple.security.cs.allow-unsigned-executable-memory). iOS gives it only to a program a debugger has attached to,
   which stays marked CS_DEBUGGED. From iOS 26, on processors with a Trusted Execution Monitor, that is not enough: the
   debugger itself must prepare the memory before it leaves. StikDebug does this on the device. Its documented protocol
   is a breakpoint with a command in x16 (docs/JIT.md). */
#ifdef DAISY_JIT
#include "jit.h"
#include <TargetConditionals.h>
#include <mach/mach.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <unistd.h>

#if TARGET_OS_IOS && !TARGET_OS_SIMULATOR
int csops(pid_t, unsigned, void *, size_t);
static int debugged(void) { uint32_t fl = 0; return !csops(getpid(), 0, &fl, sizeof fl) && fl & 0x10000000; }   /* CS_OPS_STATUS, CS_DEBUGGED */
/* iOS 27 has the monitor on every processor this runs on; iOS 26 from the A15 and the M2, the first with these instructions */
int w64_jit_monitored(void) {
    int v = 0; size_t n = sizeof v;
    if (__builtin_available(iOS 27, *)) return 1;
    if (__builtin_available(iOS 26, *)) return !sysctlbyname("hw.optional.arm.FEAT_BF16", &v, &n, 0, 0) && v;
    return 0;
}

enum { DETACH = 0, PREPARE = 1 };
static uint64_t ask(uint64_t command, uint64_t a, uint64_t n) {
    register uint64_t x0 __asm__("x0") = a, x1 __asm__("x1") = n, x16 __asm__("x16") = command;
    __asm__ volatile("brk #0xf00d" : "+r"(x0) : "r"(x1), "r"(x16) : "memory"); return x0;
}
/* no debugger answered: the breakpoint is a signal, and the answer is 0 */
static void nobody(int s, siginfo_t *si, void *uc_) { (void)s; (void)si; ucontext_t *uc = uc_; uc->uc_mcontext->__ss.__pc += 4; uc->uc_mcontext->__ss.__x[0] = 0; }
static uint64_t command(uint64_t what, uint64_t a, uint64_t n) {
    struct sigaction h = {0}, was; h.sa_sigaction = nobody; h.sa_flags = SA_SIGINFO; sigaction(SIGTRAP, &h, &was);
    uint64_t r = ask(what, a, n); sigaction(SIGTRAP, &was, 0); return r;
}
#else
static int debugged(void) { return 1; }
int w64_jit_monitored(void) { return 0; }
enum { DETACH, PREPARE };
static uint64_t command(uint64_t what, uint64_t a, uint64_t n) { (void)what; (void)a; (void)n; return 0; }
#endif

static uint8_t *both(size_t n, ptrdiff_t *alias) {
    uint8_t *run = w64_jit_monitored() ? (uint8_t *)(uintptr_t)command(PREPARE, 0, n) : mmap(0, n, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (run == MAP_FAILED || (uintptr_t)run >> 32 == 0) return 0;       /* an error is a small number */
    vm_address_t w = 0; vm_prot_t cur, max; mach_port_t me = mach_task_self();
    if (vm_remap(me, &w, n, 0, VM_FLAGS_ANYWHERE, me, (vm_address_t)run, 0, &cur, &max, VM_INHERIT_NONE)) return 0;
    if (vm_protect(me, w, n, 0, VM_PROT_READ | VM_PROT_WRITE)) { vm_deallocate(me, w, n); return 0; }
    *alias = (uint8_t *)w - run; return run;
}
uint8_t *jit_memory(size_t n, ptrdiff_t *alias) {
    if (!debugged()) return 0;
    uint8_t *run = both(n, alias); if (w64_jit_monitored()) command(DETACH, 0, 0);   /* the second view first: the debugger may be needed for it */
    return run;
}
#endif
