/* steam_api64.dll in an iOS app, where there is no Steam client: starting Steam fails, nothing is owned and nobody is
   signed in, as on a PC without Steam. The program decides what to do about it. The build leaves the program's own copy
   out (tools/build_ios.py), because it has no client to talk to here. */
#include "w64.h"
#include <TargetConditionals.h>
#if TARGET_OS_IOS
#include <stdio.h>
#define NO_CLIENT 2   /* k_ESteamAPIInitResult_NoSteamClient */
static void said(void) { static int n; if (!n++) fprintf(stderr, "steam: there is no Steam client on this device; SteamAPI_Init fails\n"); }
W64(steam_api64, SteamAPI_Init, int8_t, void) { said(); return 0; }
W64(steam_api64, SteamAPI_InitSafe, int8_t, void) { said(); return 0; }
W64(steam_api64, SteamAPI_InitFlat, int32_t, char *err) { said(); if (err) *err = 0; return NO_CLIENT; }
W64(steam_api64, SteamInternal_SteamAPI_Init, int32_t, const char *versions, char *err) { said(); if (err) *err = 0; return NO_CLIENT; }
/* "yes" means Steam is starting the program again and this copy should quit; nothing here could start it again */
W64(steam_api64, SteamAPI_RestartAppIfNecessary, int8_t, uint32_t app) { said(); return 0; }
W64(steam_api64, SteamAPI_IsSteamRunning, int8_t, void) { return 0; }
W64(steam_api64, SteamAPI_Shutdown, void, void) {}
W64(steam_api64, SteamAPI_RunCallbacks, void, void) {}
W64(steam_api64, SteamAPI_ReleaseCurrentThreadMemory, void, void) {}
W64(steam_api64, SteamAPI_RegisterCallback, void, void *cb, int32_t id) {}
W64(steam_api64, SteamAPI_UnregisterCallback, void, void *cb) {}
W64(steam_api64, SteamAPI_RegisterCallResult, void, void *cb, uint64_t call) {}
W64(steam_api64, SteamAPI_UnregisterCallResult, void, void *cb, uint64_t call) {}
W64(steam_api64, SteamAPI_GetHSteamUser, int32_t, void) { return 0; }
W64(steam_api64, SteamAPI_GetHSteamPipe, int32_t, void) { return 0; }
W64(steam_api64, SteamAPI_ManualDispatch_Init, void, void) {}
W64(steam_api64, SteamAPI_ManualDispatch_RunFrame, void, int32_t pipe) {}
W64(steam_api64, SteamAPI_ManualDispatch_GetNextCallback, int8_t, int32_t pipe, void *msg) { return 0; }
W64(steam_api64, SteamAPI_ManualDispatch_FreeLastCallback, void, int32_t pipe) {}
W64(steam_api64, SteamInternal_ContextInit, void *, void *data) { return 0; }
W64(steam_api64, SteamInternal_CreateInterface, void *, const char *version) { return 0; }
W64(steam_api64, SteamInternal_FindOrCreateUserInterface, void *, int32_t user, const char *version) { return 0; }
W64(steam_api64, SteamInternal_FindOrCreateGameServerInterface, void *, int32_t user, const char *version) { return 0; }
#endif
