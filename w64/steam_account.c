/* Steam in a 64-bit iOS app for a player who owns the game: Steam on the Mac confirmed it during the build, and the app
   keeps that profile in the Keychain (ios/SteamProfile.m). There is no Steam client on the device, so everything is
   answered as Steam does offline: the player is known and owns this game, and there are no friends, achievements, cloud
   saves, other content or servers. No ticket is made up, so a server that asks Steam refuses the player.
   Without a profile nothing here is used, and w64/steam_none.c answers that there is no Steam. */
#include "w64.h"
#include <TargetConditionals.h>
#if TARGET_OS_IOS && __has_include("steam_answers.h")
#include "steam_answers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
uint64_t pe2_ios_steam_id(void);
extern const uint32_t pe2_ios_steam_appid;
void *w64_steam_interface(const char *version);

static WINAPI64 uint64_t sa_nothing(void *self) { return 0; }
static WINAPI64 double sa_no_number(void *self) { return 0; }
static WINAPI64 const char *sa_no_text(void *self) { return ""; }
static WINAPI64 const char *sa_english(void *self) { return "english"; }
static WINAPI64 uint64_t sa_yes(void *self) { return 1; }
static WINAPI64 uint64_t sa_one(void *self) { return 1; }
static WINAPI64 uint32_t sa_app_id(void *self) { return pe2_ios_steam_appid; }
static WINAPI64 uint64_t sa_this_app(void *self, uint32_t app) { return app == pe2_ios_steam_appid; }
static WINAPI64 void *sa_steam_id(void *self, uint64_t *id) { *id = pe2_ios_steam_id(); return id; }
static WINAPI64 uint32_t sa_no_ticket(void *self, void *to, int32_t room, uint32_t *length) { if (length) *length = 0; return 0; }
static WINAPI64 void *sa_interface0(void *self, const char *v) { return w64_steam_interface(v); }
static WINAPI64 void *sa_interface1(void *self, int32_t pipe, const char *v) { return w64_steam_interface(v); }
static WINAPI64 void *sa_interface2(void *self, int32_t user, int32_t pipe, const char *v) { return w64_steam_interface(v); }
#define EMPTY_STRUCT(n) static WINAPI64 void *sa_struct##n(void *self, void *to) { memset(to, 0, n); return to; }
STEAM_STRUCTS(EMPTY_STRUCT)
#define STEAM_ANSWERS
#undef STEAM_STRUCTS
#include "steam_answers.h"

enum { interfaces = sizeof sa_interfaces / sizeof *sa_interfaces };
void *w64_steam_interface(const char *version) {
    static struct { void *const *vtable; void *room[4]; } objects[interfaces];
    if (!version || !pe2_ios_steam_id()) return 0;
    for (int i = 0; i < interfaces; i++) if (!strcmp(sa_interfaces[i].name, version)) {
        objects[i].vtable = sa_interfaces[i].vtable;
        return &objects[i];
    }
    fprintf(stderr, "steam: %s is not known here\n", version);
    return 0;
}
#elif TARGET_OS_IOS
void *w64_steam_interface(const char *version) { return 0; }
#endif
