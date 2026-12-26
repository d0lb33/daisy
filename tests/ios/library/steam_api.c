/* Launcher Test's own steam_api.dll. The app has functions of the same names, which must not answer for this one. */
int __stdcall DllMain(void *h, unsigned why, void *x) { return 1; }
__declspec(dllexport) int __cdecl SteamAPI_Init(void) { return 42; }
