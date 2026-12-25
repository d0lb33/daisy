/* steam_api64.dll in an iOS app, where there is no Steam client. A game built with the owner's Steam account
   (--steam account) starts Steam and gets the interfaces of w64/steam_account.c. In any other, starting Steam fails,
   nothing is owned and nobody is signed in, as on a PC without Steam. The program decides what to do about it. The
   build leaves the program's own copy out (tools/build_ios.py), because it has no client to talk to here. */
#include "w64.h"
#include <TargetConditionals.h>
#if TARGET_OS_IOS
#include <stdio.h>
#include <string.h>
#define NO_CLIENT 2   /* k_ESteamAPIInitResult_NoSteamClient */
uint64_t pe2_ios_steam_id(void);                       /* ios/SteamProfile.m */
void *w64_steam_interface(const char *version);        /* w64/steam_account.c */
static int g_started;
static int start(void) {
    if (pe2_ios_steam_id()) return g_started = 1;
    static int n; if (!n++) fprintf(stderr, "steam: there is no Steam client on this device; SteamAPI_Init fails\n");
    return 0;
}
W64(steam_api64, SteamAPI_Init, int8_t, void) { return start(); }
W64(steam_api64, SteamAPI_InitSafe, int8_t, void) { return start(); }
W64(steam_api64, SteamAPI_InitFlat, int32_t, char *err) { if (err) *err = 0; return start() ? 0 : NO_CLIENT; }
W64(steam_api64, SteamInternal_SteamAPI_Init, int32_t, const char *versions, char *err) { if (err) *err = 0; return start() ? 0 : NO_CLIENT; }
/* "yes" means Steam is starting the program again and this copy should quit; nothing here could start it again */
W64(steam_api64, SteamAPI_RestartAppIfNecessary, int8_t, uint32_t app) { return 0; }
W64(steam_api64, SteamAPI_IsSteamRunning, int8_t, void) { return g_started; }
W64(steam_api64, SteamAPI_Shutdown, void, void) { g_started = 0; }
W64(steam_api64, SteamAPI_RunCallbacks, void, void) {}
W64(steam_api64, SteamAPI_ReleaseCurrentThreadMemory, void, void) {}
W64(steam_api64, SteamAPI_RegisterCallback, void, void *cb, int32_t id) {}
W64(steam_api64, SteamAPI_UnregisterCallback, void, void *cb) {}
W64(steam_api64, SteamAPI_RegisterCallResult, void, void *cb, uint64_t call) {}
W64(steam_api64, SteamAPI_UnregisterCallResult, void, void *cb, uint64_t call) {}
W64(steam_api64, SteamAPI_GetHSteamUser, int32_t, void) { return g_started; }
W64(steam_api64, SteamAPI_GetHSteamPipe, int32_t, void) { return g_started; }
W64(steam_api64, SteamAPI_ManualDispatch_Init, void, void) {}
W64(steam_api64, SteamAPI_ManualDispatch_RunFrame, void, int32_t pipe) {}
W64(steam_api64, SteamAPI_ManualDispatch_GetNextCallback, int8_t, int32_t pipe, void *msg) { return 0; }
W64(steam_api64, SteamAPI_ManualDispatch_FreeLastCallback, void, int32_t pipe) {}
/* the game's data: its function that fetches the interfaces, the start of Steam it did so for, and the interfaces */
W64(steam_api64, SteamInternal_ContextInit, void *, void **data) {
    if (!g_started) return 0;
    if (data[1] != (void *)1) { if (data[0]) GCALL(uint64_t, data[0], 1, data + 2); data[1] = (void *)1; }
    return data + 2;
}
W64(steam_api64, SteamInternal_CreateInterface, void *, const char *version) { return g_started ? w64_steam_interface(version) : 0; }
W64(steam_api64, SteamInternal_FindOrCreateUserInterface, void *, int32_t user, const char *version) { return g_started ? w64_steam_interface(version) : 0; }
W64(steam_api64, SteamInternal_FindOrCreateGameServerInterface, void *, int32_t user, const char *version) { return 0; }
#endif
