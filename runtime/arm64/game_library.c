/* The part of game.dylib that is not the game: the way from translated code to the runtime in the app, and what the app
   reads of the game (runtime/game_library.h). tools/build_library.py links it with the game's manifest and guest archive. */
#include "../pe2.h"
#define A64_PINNED_REGS 1
#include "x86cpu.h"
#include "../game_library.h"

A64_WAYS;               /* here, because translated code reads it without a detour */

#include "game_stubs.h"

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
