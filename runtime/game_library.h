/* A game as a library of its own, for the app that holds many (ios/Library.m, tools/build_library.py).
 *
 * Everywhere else the translated game is linked into the app. Here the app carries only the runtime, and game.dylib carries
 * what tools/build_ios.py generates for one game: its translated code and its manifest. The library needs no symbol of the
 * app, because the app's executable is not always the process's (LiveContainer). They meet in daisy_game_entry.
 *
 * The app is compiled with this file in front of every source (GCC_PREFIX_HEADER). It turns the names the manifest defines
 * into what the loaded game says they are, in declarations and uses alike, so the runtime's own sources and the headers that
 * translated code is compiled with stay as they are. */
#pragma once
#include <stdint.h>

#define DAISY_GAME_MAGIC 0x54504731u    /* TPG1. A change of either struct below needs another */

#ifdef DAISY_LIBRARY_HOST
#define pe2_modules         (*daisy_modules_at)
#define pe2_api_args        (*daisy_api_args_at)
#define pe2_napi_args       (*daisy_napi_args_at)
#define pe2_program_exe     (*daisy_program_exe_at)
#define pe2_ios_app_name    (*daisy_app_name_at)
#define pe2_ios_steam_appid (*daisy_steam_appid_at)
#define pe2_ios_movies_dir  (*daisy_movies_dir_at)
#define pe2_ios_bundle_id   (*daisy_bundle_id_at)
#define pe2_ios_args        (*daisy_args_at)
#define a64_ways            (*daisy_ways_at)
#ifdef __OBJC__
/* The game's own folder once one is chosen: what a build of one game has in its app. */
#import <Foundation/Foundation.h>
@interface NSBundle (DaisyLibrary)
@property(class, readonly) NSBundle *daisyGameBundle;
@end
#define mainBundle daisyGameBundle
#endif
#endif

/* what translated code calls. runtime/arm64/game_library.c has these in this order */
typedef struct daisy_engine {
    void *leave, *safepoint, *spin, *unimpl, *trap, *cpuid, *rdtsc;
} daisy_engine;

typedef struct {
    uint32_t magic, size;
    uint64_t abi;                       /* of the headers it was compiled with (DAISY_ABI); the app has its own to compare */
    const void *modules, *api_args;
    const uint32_t *napi_args, *steam_appid;
    const char **program_exe, **app_name, **movies_dir, **bundle_id, **args;
    void *ways;                         /* where each address leads (runtime/arm64/pinned.h), filled by the runtime */
} daisy_game;

typedef const daisy_game *(*daisy_game_entry_fn)(const daisy_engine *engine, uint32_t size);
#define DAISY_GAME_ENTRY "daisy_game_entry"
