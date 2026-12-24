/* Freestanding Win64 smoke test. Only the Windows ABI is needed, no game files. */
typedef unsigned U;
typedef unsigned long long Token;
typedef int (*Method)(void *, ...);
typedef Method **Device;
__declspec(dllimport) int CoGetContextToken(Token *);
__declspec(dllimport) int D3D11CreateDevice(void *, U, void *, U, const U *, U, U, Device *, U *, void **);
__declspec(dllimport) void ExitProcess(U);

__declspec(dllimport) void *CreateThread(void *, Token, U (*)(void *), void *, U, U *);
__declspec(dllimport) U SuspendThread(void *);
__declspec(dllimport) U ResumeThread(void *);
__declspec(dllimport) int GetThreadContext(void *, void *);
__declspec(dllimport) void Sleep(U);
static volatile U phase;
static U worker(void *arg) {
    phase = 1;
    while (phase == 1) Sleep(1);
    return 0;
}

__declspec(dllimport) int ClipCursor(const int *);
__declspec(dllimport) int GetClipCursor(int *);

static void check_clip(void) {
    int screen[4], got[4], box[4] = {12, 34, 412, 234};
    if (!GetClipCursor(screen) || !ClipCursor(box) || !GetClipCursor(got)) ExitProcess(61);
    for (U i = 0; i < 4; i++) if (got[i] != box[i]) ExitProcess(62);
    box[2] = 13;
    box[3] = 35;
    if (!ClipCursor(box) || !GetClipCursor(got) || got[2] != 13 || got[3] != 35) ExitProcess(63);
    if (!ClipCursor(0) || !GetClipCursor(got)) ExitProcess(64);
    for (U i = 0; i < 4; i++) if (got[i] != screen[i]) ExitProcess(65);
}

void entry(void) {
    check_clip();
    volatile Token in = 0x123456789abcdef0ULL, out = 0;
    __asm__ volatile("movq %1, %%mm1; movq %%mm1, %0; emms" : "=m"(out) : "m"(in) : "mm1");
    if (out != in) ExitProcess(51);
    void *thread = CreateThread(0, 0, worker, 0, 0, 0);
    if (!thread) ExitProcess(52);
    for (U j = 0; !phase && j < 2000; ++j) Sleep(1);
    if (!phase || SuspendThread(thread) != 0) ExitProcess(53);
    __declspec(align(16)) Token context[0x4d0/8];
    context[0x30/8] = 0x100003;
    int ok = GetThreadContext(thread, context);
    phase = 2;
    if (ResumeThread(thread) != 1) ExitProcess(54);
    if (!ok || !context[0x98/8]) ExitProcess(55);

    Token t = 0;
    /* Before CoInitialize, success with a null token would crash COM consumers. */
    if (CoGetContextToken(&t) >= 0 && !t) ExitProcess(11);
    Device d = 0;
    void *ctx = 0;
    U level = 0;
    if (D3D11CreateDevice(0, 1, 0, 0, 0, 0, 7, &d, &level, &ctx) < 0 || !d) ExitProcess(12);
    const U formats[] = {10, 41, 54, 61}; /* RGBA16F, R32F, R16F, R8 UNORM */
    for (U i = 0; i < sizeof formats / sizeof formats[0]; ++i) {
        U fmt = formats[i], flags = 0;
        if ((*d)[29](d, fmt, &flags) < 0 || !(flags & 0x02000000)) ExitProcess(20 + i);
        U tex[] = {32, 32, 1, 16, fmt, 1, 0, 0, 0x88, 0, 0};
        void *r = 0;
        if ((*d)[5](d, tex, (void *)0, &r) < 0 || !r) ExitProcess(30 + i);
        for (U first = 0; first <= 8; first += 8) {
            U view[] = {fmt, 5, 0, first, ~0u}; /* TEXTURE2DARRAY, remaining slices */
            void *uav = 0;
            if ((*d)[8](d, r, view, &uav) < 0 || !uav) ExitProcess(40 + i);
            (*((Method **)uav))[2](uav);
        }
        (*((Method **)r))[2](r);
    }
    ExitProcess(0);
}
