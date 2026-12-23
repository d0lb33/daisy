/* A callback must not run on its submitter. Waiting for completion must see
   the callback's stores, and the callback may close its own work object. */
typedef unsigned U;
typedef void (__stdcall *Callback)(void *, void *, void *);
#define WIN __declspec(dllimport)
WIN U __stdcall GetCurrentThreadId(void);
WIN void *__stdcall CreateThreadpoolWork(Callback, void *, void *);
WIN void __stdcall SubmitThreadpoolWork(void *);
WIN void __stdcall WaitForThreadpoolWorkCallbacks(void *, U);
WIN void __stdcall CloseThreadpoolWork(void *);
WIN void __stdcall Sleep(U);
static volatile U id, done;
static void __stdcall worker(void *instance, void *ctx, void *work) {
    if (!instance || !work) return;
    if (ctx) { CloseThreadpoolWork(work); done = 1; }
    else id = GetCurrentThreadId();
}
U entry(void) {
    U tid = GetCurrentThreadId();
    void *w = CreateThreadpoolWork(worker, 0, 0);
    SubmitThreadpoolWork(w);
    WaitForThreadpoolWorkCallbacks(w, 0);
    CloseThreadpoolWork(w);
    if (!id || id == tid) return 41;
    w = CreateThreadpoolWork(worker, (void *)1, 0);
    SubmitThreadpoolWork(w);
    for (U i = 0; i < 500 && !done; i++) Sleep(2);
    return done ? 123 : 42;
}
