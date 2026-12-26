/* The way from a game's translated code to the runtime in the app, for both kinds of game.dylib (runtime/game_library.h). */
#include <stddef.h>

__attribute__((visibility("hidden"))) daisy_engine daisy_engine_calls;

/* Each passes every register on as it is. x16 is free between a call and its target, as the linker's own stubs use it. */
#define STUB(name, field) __asm__(".text\n.p2align 2\n.private_extern _" name "\n.globl _" name "\n_" name ":\n" \
    "adrp x16, _daisy_engine_calls@PAGE\nadd x16, x16, _daisy_engine_calls@PAGEOFF\nldr x16, [x16, #" #field "]\nbr x16\n");
STUB("a64_leave", 0) STUB("a64_safepoint", 8) STUB("a64_spin", 16) STUB("a64_unimpl", 24)
STUB("a64_trap", 32) STUB("a64_cpuid", 40) STUB("a64_rdtsc", 48)
_Static_assert(offsetof(daisy_engine, leave) == 0 && offsetof(daisy_engine, safepoint) == 8 && offsetof(daisy_engine, spin) == 16 &&
               offsetof(daisy_engine, unimpl) == 24 && offsetof(daisy_engine, trap) == 32 && offsetof(daisy_engine, cpuid) == 40 &&
               offsetof(daisy_engine, rdtsc) == 48, "the stubs above");
