/* The browser under the runtime: how the program starts, what the page is told, rests, thread numbers and sound.
   The program runs on a worker (PROXY_TO_PTHREAD), so it may wait as it does on Windows while the page stays free. */
#include "../pe2.h"
#include "web.h"
#include <AudioToolbox/AudioToolbox.h>
#include <emscripten.h>
#include <emscripten/threading.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

const struct mach_header_64 _mh_execute_header;

/* ---- threads */
void web_rest(uint64_t ns) { emscripten_thread_sleep((double)ns / 1e6); }
uint32_t web_tid_of(pthread_t t) { return ((uint32_t)(uintptr_t)t >> 3) & 0x0fffffff; }
uint32_t web_tid(void) { return web_tid_of(pthread_self()); }
int pthread_main_np(void) { return emscripten_is_main_browser_thread(); }

/* ---- the page. Without one (the tests, under Node) it all goes to the log. */
void web_status(const char *what) {
    fprintf(stderr, "web: %s\n", what);
    MAIN_THREAD_EM_ASM({ if (Module.onStatus) Module.onStatus(UTF8ToString($0)); }, what);
}
void web_title(const char *title) { MAIN_THREAD_EM_ASM({ if (Module.onTitle) Module.onTitle(UTF8ToString($0)); }, title); }
void web_pointer(int held) { MAIN_THREAD_ASYNC_EM_ASM({ if (Module.onPointer) Module.onPointer($0); }, held); }
int web_ask(const char *title, const char *message, int choice) {
    return MAIN_THREAD_EM_ASM_INT({
        const t = UTF8ToString($0) + "\n\n" + UTF8ToString($1);
        if (typeof window == "undefined") return 1;
        if ($2) return window.confirm(t) ? 1 : 0;
        window.alert(t); return 1;
    }, title, message, choice);
}

/* ---- sound. The mixers fill buffers for Core Audio's queue; here a thread of the queue's own asks for them and puts them in
   a ring that the page's audio thread reads (page.js, sound.js). The ring is also read by the clock when nobody listens,
   because games time themselves by their sound. */
enum { RING = 8192 };                                               /* frames; a power of 2 */
typedef struct { _Atomic uint32_t w, r, live; uint32_t pad; float s[RING * 2]; } ring;   /* sound.js knows this layout */
struct AudioQueue { ring *out; AudioQueueOutputCallback cb; void *ud; double rate; AudioQueueBufferRef q[8]; int n; _Atomic int run; int began; pthread_mutex_t m; };
OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *f, AudioQueueOutputCallback cb, void *ud, void *loop, void *mode, uint32_t flags, AudioQueueRef *out) {
    (void)loop; (void)mode; (void)flags;
    AudioQueueRef q = calloc(1, sizeof *q); q->out = calloc(1, sizeof(ring)); q->cb = cb; q->ud = ud; q->rate = f->mSampleRate; pthread_mutex_init(&q->m, 0);
    *out = q; return 0;
}
OSStatus AudioQueueAllocateBuffer(AudioQueueRef q, uint32_t n, AudioQueueBufferRef *b) { (void)q; *b = malloc(sizeof **b); (*b)->mAudioData = calloc(1, n); (*b)->mAudioDataByteSize = n; return 0; }
OSStatus AudioQueueEnqueueBuffer(AudioQueueRef q, AudioQueueBufferRef b, uint32_t n, const void *d) {
    (void)n; (void)d; pthread_mutex_lock(&q->m); int ok = q->n < 8; if (ok) q->q[q->n++] = b; pthread_mutex_unlock(&q->m); return ok ? 0 : -1;
}
static void *sound_main(void *x) {
    AudioQueueRef q = x; ring *o = q->out; double t0 = emscripten_get_now(); uint32_t live = 0, r0 = 0;
    while (q->run) {
        uint32_t w = o->w, r = o->r; double now = emscripten_get_now();
        if (o->live != live) { live = o->live; t0 = now; r0 = r; }     /* the page took some */
        else if (now - t0 > 250) { uint32_t to = r0 + (uint32_t)((now - t0 - 250) * q->rate / 1000); if ((int32_t)(to - r) > 0) { o->r = r = (int32_t)(w - to) < 0 ? w : to; } }
        pthread_mutex_lock(&q->m); AudioQueueBufferRef b = q->n && w - r + q->q[0]->mAudioDataByteSize / 8 <= 2560 ? q->q[0] : 0;
        if (b) { q->n--; memmove(q->q, q->q + 1, q->n * sizeof *q->q); } pthread_mutex_unlock(&q->m);
        if (!b) { emscripten_thread_sleep(2); continue; }
        uint32_t n = b->mAudioDataByteSize / 8; const float *s = b->mAudioData;
        for (uint32_t i = 0; i < n; i++) { uint32_t k = (w + i) & (RING - 1); o->s[2 * k] = s[2 * i]; o->s[2 * k + 1] = s[2 * i + 1]; }
        o->w = w + n;
        q->cb(q->ud, q, b);                                          /* fills it again and gives it back */
    }
    return 0;
}
OSStatus AudioQueueStart(AudioQueueRef q, const void *t) {
    (void)t; if (atomic_exchange(&q->run, 1)) return 0;
    if (!q->began) { q->began = 1; MAIN_THREAD_ASYNC_EM_ASM({ if (Module.onSound) Module.onSound($0, $1, $2); }, q->out, RING, q->rate); }
    pthread_t th; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 256 << 10); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &at, sound_main, q)) { q->run = 0; return -1; }
    return 0;
}
OSStatus AudioQueueStop(AudioQueueRef q, bool now) { (void)now; q->run = 0; return 0; }

/* ---- the program */
extern const char *pe2_program_exe, *pe2_gamedir_win;
void pe2_init(int argc, char **argv); void pe2_run(const char *exe);
void pe2_set_cwd_win(const char *path); void pe2_set_cmdline(const char *exe_win, int argc, char **argv);
static _Thread_local jmp_buf t_exit; static _Thread_local int t_armed; static uint32_t g_code;
void pe2_host_exit(uint32_t code, uint32_t caller) { (void)caller; if (t_armed) { g_code = code; longjmp(t_exit, 1); } pthread_exit(0); }

#ifdef WEB_OPFS
#include <emscripten/wasmfs.h>
#endif
int main(int argc, char **argv) {
#ifdef WEB_OPFS
    /* the browser's own private file store; the page put the game's files there */
    int bad = wasmfs_create_directory("/store", 0777, wasmfs_create_opfs_backend());
    if (bad) { web_status("This browser cannot open its private file store."); return 1; }
#endif
    if (argc > 1) setenv("PE2_ROOT", argv[1], 1);
    char *none[] = {(char *)pe2_program_exe, 0};
    pe2_init(1, none);
    pe2_set_cwd_win(pe2_gamedir_win);
    char exe[512]; snprintf(exe, sizeof exe, "%s\\%s", pe2_gamedir_win, pe2_module_rel(pe2_program_exe));
    pe2_set_cmdline(exe, 0, 0);
    web_status("Running");
    t_armed = 1;
    if (!setjmp(t_exit)) pe2_run(pe2_program_exe);
    t_armed = 0;
    char said[80]; snprintf(said, sizeof said, "The game ended (code %u).", g_code); web_status(said);
    fflush(0); emscripten_force_exit((int)g_code);
}

uint32_t pe2_wic_create(void) { return 0; }                          /* no imaging component yet: runtime/wic.m */
