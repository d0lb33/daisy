/* The part of game.dylib that is not the game: the way from translated code to the runtime in the app, and what the app
   reads of the game (runtime/game_library.h). tools/build_library.py links it with the game's manifest and guest archive. */
#include "../pe2.h"
#define A64_PINNED_REGS 1
#include "x86cpu.h"
#include "../game_library.h"
#include <stddef.h>

A64_WAYS;               /* here, because translated code reads it without a detour */

__attribute__((visibility("hidden"))) daisy_engine daisy_engine_calls;

/* Each passes every register on as it is. x16 is free between a call and its target, as the linker's own stubs use it. */
#define STUB(name, field) __asm__(".text\n.p2align 2\n.private_extern _" name "\n.globl _" name "\n_" name ":\n" \
    "adrp x16, _daisy_engine_calls@PAGE\nadd x16, x16, _daisy_engine_calls@PAGEOFF\nldr x16, [x16, #" #field "]\nbr x16\n");
STUB("a64_leave", 0) STUB("a64_safepoint", 8) STUB("a64_spin", 16) STUB("a64_unimpl", 24)
STUB("a64_trap", 32) STUB("a64_cpuid", 40) STUB("a64_rdtsc", 48)
_Static_assert(offsetof(daisy_engine, leave) == 0 && offsetof(daisy_engine, safepoint) == 8 && offsetof(daisy_engine, spin) == 16 &&
               offsetof(daisy_engine, unimpl) == 24 && offsetof(daisy_engine, trap) == 32 && offsetof(daisy_engine, cpuid) == 40 &&
               offsetof(daisy_engine, rdtsc) == 48, "the stubs above");

extern const pe2_modreg pe2_modules[];
extern const uint32_t pe2_ios_steam_appid;
extern const char *pe2_ios_app_name, *pe2_ios_movies_dir, *pe2_ios_bundle_id, *pe2_ios_args;

__attribute__((visibility("default"))) const daisy_game *daisy_game_entry(const daisy_engine *engine, uint32_t size) {
    static daisy_game g;
    if (size != sizeof daisy_engine_calls) return 0;
    daisy_engine_calls = *engine;
    g = (daisy_game){DAISY_GAME_MAGIC, sizeof g, DAISY_ABI, pe2_modules, pe2_api_args, &pe2_napi_args, &pe2_ios_steam_appid,
                     &pe2_program_exe, &pe2_ios_app_name, &pe2_ios_movies_dir, &pe2_ios_bundle_id, &pe2_ios_args, a64_ways};
    return &g;
}
