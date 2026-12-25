/* The Steam calls a 64-bit game makes at its start (Farming Simulator 19's), through the interfaces' method tables. */
typedef unsigned U; typedef unsigned long long U64;
#define API(t) __declspec(dllimport) t
API(char) SteamAPI_Init(void);
API(char) SteamAPI_RestartAppIfNecessary(U);
API(int) SteamAPI_GetHSteamUser(void);
API(int) SteamAPI_GetHSteamPipe(void);
API(void *) SteamInternal_CreateInterface(const char *);
API(void *) SteamInternal_ContextInit(void *);
API(void) SteamAPI_RunCallbacks(void);
API(void) SteamAPI_Shutdown(void);
API(void *) GetStdHandle(U);
API(int) WriteFile(void *, const void *, U, U *, void *);
API(void) ExitProcess(U);

#define CALL(type, object, slot, types) ((type (*)types)(*(void ***)(object))[slot])
static void say(const char *s) { U n = 0, w; while (s[n]) n++; WriteFile(GetStdHandle((U)-12), s, n, &w, 0); }
static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int fetched;
static void fetch(void **interfaces) { fetched++; interfaces[0] = SteamInternal_CreateInterface("SteamClient017"); }
static void *context[3 + 8] = {(void *)fetch};

static int check(void) {
    if (SteamAPI_RestartAppIfNecessary(APP)) return 1;
    if (!SteamAPI_Init()) return 2;
    int user = SteamAPI_GetHSteamUser(), pipe = SteamAPI_GetHSteamPipe();
    void *client = SteamInternal_CreateInterface("SteamClient017");
    if (!user || !pipe || !client || SteamInternal_CreateInterface("SteamClient999")) return 3;
    void *u = CALL(void *, client, 5, (void *, int, int, const char *))(client, user, pipe, "SteamUser019");
    void *friends = CALL(void *, client, 8, (void *, int, int, const char *))(client, user, pipe, "SteamFriends015");
    void *utils = CALL(void *, client, 9, (void *, int, const char *))(client, pipe, "SteamUtils008");
    void *apps = CALL(void *, client, 15, (void *, int, int, const char *))(client, user, pipe, "STEAMAPPS_INTERFACE_VERSION008");
    if (!u || !friends || !utils || !apps) return 4;
    U64 id = 0, owner = 0;
    if (!CALL(char, u, 1, (void *))(u)) return 5;
    if (*CALL(U64 *, u, 2, (void *, U64 *))(u, &id) != id || !id) return 6;
    if (!CALL(char, apps, 0, (void *))(apps) || !same(CALL(const char *, apps, 4, (void *))(apps), "english")) return 7;
    if (!CALL(char, apps, 6, (void *, U))(apps, APP) || CALL(char, apps, 6, (void *, U))(apps, 480)) return 8;
    if (CALL(char, apps, 7, (void *, U))(apps, 1)) return 9;                   /* other content is not claimed */
    CALL(U64 *, apps, 20, (void *, U64 *))(apps, &owner);
    if (owner != id || CALL(U, utils, 9, (void *))(utils) != APP) return 10;
    if (CALL(const char *, friends, 0, (void *))(friends)[0]) return 11;       /* a name is a pointer, and empty */
    U length = 77; char room[64];
    if (CALL(U, u, 13, (void *, void *, int, U *))(u, room, 64, &length) || length) return 12;   /* no ticket is made up */
    void **c = SteamInternal_ContextInit(context);
    if (c != context + 2 || c[0] != client || SteamInternal_ContextInit(context) != c || fetched != 1) return 13;
    SteamAPI_RunCallbacks();
    SteamAPI_Shutdown();
    return 0;
}
void entry(void) {
    int bad = check();
    char text[] = "steam64: failed at 00\n";
    text[19] += bad / 10; text[20] += bad % 10;
    say(bad ? text : "steam64: passed\n");
    ExitProcess(bad);
}
