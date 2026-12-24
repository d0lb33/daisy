/* Android under the runtime: how the program starts, what the app is told and tells it, the screen, sound and the log. The
   program runs on a thread of its own, so it may wait as it does on Windows while the app's thread stays free. */
#ifndef DAISY_HOST64
#include "../pe2.h"
#endif
#include "../portable/page.h"
#include "../../ios/TouchState.h"
#include <AudioToolbox/AudioToolbox.h>
#ifndef DAISY_HOST64
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#endif
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <fcntl.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

const struct mach_header_64 _mh_execute_header;
static JavaVM *g_vm; static jclass g_app;                          /* none when run from a shell (boot.c) */

/* ---- threads */
uint32_t host_tid(void) { return (uint32_t)gettid(); }
uint32_t host_tid_of(pthread_t t) { return (uint32_t)pthread_gettid_np(t); }
int pthread_main_np(void) { return gettid() == getpid(); }
static JNIEnv *env(void) {
    JNIEnv *e = 0; if (!g_vm) return 0;
    if ((*g_vm)->GetEnv(g_vm, (void **)&e, JNI_VERSION_1_6) != JNI_OK) (*g_vm)->AttachCurrentThreadAsDaemon(g_vm, &e, 0);
    return e;
}

/* ---- the app */
static void tell(const char *method, const char *text) {
    JNIEnv *e = env(); if (!e) return;
    jstring s = (*e)->NewStringUTF(e, text); (*e)->CallStaticVoidMethod(e, g_app, (*e)->GetStaticMethodID(e, g_app, method, "(Ljava/lang/String;)V"), s); (*e)->DeleteLocalRef(e, s);
}
void host_status(const char *what) { fprintf(stderr, "app: %s\n", what); tell("onStatus", what); }
void host_title(const char *title) { fprintf(stderr, "app: title %s\n", title); }
static _Atomic int g_held;
void host_pointer(int held) { g_held = held; }                      /* a finger drags the view then (Game.java) */
int host_ask(const char *title, const char *message, int choice) {
    JNIEnv *e = env(); if (!e) return 1;
    jstring t = (*e)->NewStringUTF(e, title), m = (*e)->NewStringUTF(e, message);
    int r = (*e)->CallStaticIntMethod(e, g_app, (*e)->GetStaticMethodID(e, g_app, "ask", "(Ljava/lang/String;Ljava/lang/String;Z)I"), t, m, (jboolean)(choice != 0));
    (*e)->DeleteLocalRef(e, t); (*e)->DeleteLocalRef(e, m); return r;
}

/* ---- the controller: the app adds what is touched on the screen to what a real one says. Player one is always there. */
static TouchState g_pad; static pthread_mutex_t g_padm = PTHREAD_MUTEX_INITIALIZER; static int g_dinput;
static double secs(void) { return mach_absolute_time() / 1e9; }
uint32_t xstate(uint32_t i, uint32_t *packet, xpad *out, int guide) {
    (void)guide; if (i > 3) return 160; if (i) return 1167;
    pthread_mutex_lock(&g_padm); xpad p = touch_sample(&g_pad, (xpad){0}, secs()); uint32_t n = g_pad.packet; pthread_mutex_unlock(&g_padm);
    if (packet) *packet = n; if (out) *out = p; return 0;
}
/* only when the build asks for it, so a game that knows both kinds does not find two */
#ifndef DAISY_HOST64
int pe2_di_pad(xpad *p) { return g_dinput && (!p || !xstate(0, 0, p, 0)); }
#endif

/* ---- the screen. The app gives a window and takes it back when it is out of sight; the program waits at its next frame
   until there is one again, and its sound with it. */
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_c = PTHREAD_COND_INITIALIZER;
static ANativeWindow *g_win; static int g_new, g_front = 1, g_w, g_h, g_drawing;
#ifdef DAISY_HOST64
#include "screen64.h"
#else
static EGLDisplay g_dpy; static EGLConfig g_cfg; static EGLContext g_ctx; static EGLSurface g_off, g_on;
static int has(const char *all, const char *n) { return all && strstr(all, n) != 0; }

void (*host_gl_mask)(GLuint, GLboolean, GLboolean, GLboolean, GLboolean);
static _Atomic int g_held; static _Thread_local int t_has;           /* who draws: below */
int host_gl_open(int w, int h) {
    t_has = g_held = 1;
    static const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    static const EGLint es3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}; EGLint n = 0;
    g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(g_dpy, 0, 0) || !eglChooseConfig(g_dpy, want, &g_cfg, 1, &n) || !n || !(g_ctx = eglCreateContext(g_dpy, g_cfg, EGL_NO_CONTEXT, es3))) {
        fprintf(stderr, "d3d: no OpenGL ES 3 (EGL error %#x)\n", eglGetError()); return 0; }
    host_gl_size(w, h);
    if (!eglMakeCurrent(g_dpy, g_off, g_off, g_ctx)) { fprintf(stderr, "d3d: the context cannot be used (EGL error %#x)\n", eglGetError()); return 0; }
    const char *x = (const char *)glGetString(GL_EXTENSIONS);
    const char *mask = strstr((const char *)glGetString(GL_VERSION), "ES 3.2") ? "glColorMaski" : has(x, "GL_EXT_draw_buffers_indexed") ? "glColorMaskiEXT" : has(x, "GL_OES_draw_buffers_indexed") ? "glColorMaskiOES" : 0;
    if (mask) *(void **)&host_gl_mask = (void *)eglGetProcAddress(mask);
    if (getenv("PE2_TRACE_D3D")) fprintf(stderr, "d3d: %s: %s\n", (const char *)glGetString(GL_VERSION), x);
    return 1 | (has(x, "GL_EXT_texture_compression_s3tc") || (has(x, "GL_EXT_texture_compression_dxt1") && has(x, "GL_ANGLE_texture_compression_dxt3") && has(x, "GL_ANGLE_texture_compression_dxt5")) ? GL_S3TC : 0)
             | (has(x, "GL_EXT_texture_filter_anisotropic") ? GL_ANISO : 0) | (has(x, "GL_EXT_color_buffer_float") ? GL_FLOATS : 0) | (has(x, "GL_OES_texture_float_linear") ? GL_FLOAT_LINEAR : 0) | (has(x, "GL_EXT_depth_clamp") ? GL_CLAMP : 0);
}
void host_gl_size(int w, int h) {                                    /* frames are the program's size; the screen's own scaler enlarges them */
    EGLSurface was = g_off; const EGLint size[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
    g_off = eglCreatePbufferSurface(g_dpy, g_cfg, size);
    pthread_mutex_lock(&g_m); g_w = w; g_h = h; g_new = 1; pthread_mutex_unlock(&g_m);
    if (was) { eglMakeCurrent(g_dpy, g_off, g_off, g_ctx); eglDestroySurface(g_dpy, was); }
    JNIEnv *e = env(); if (e) (*e)->CallStaticVoidMethod(e, g_app, (*e)->GetStaticMethodID(e, g_app, "onSize", "(II)V"), w, h);
}
static void take_window(void) {                                      /* g_m held: draws where the app's window is now */
    eglMakeCurrent(g_dpy, g_off, g_off, g_ctx);
    if (g_on) { eglDestroySurface(g_dpy, g_on); g_on = 0; }
    g_new = 0; if (!g_win) return;
    ANativeWindow_setBuffersGeometry(g_win, g_w, g_h, 0);
    g_on = eglCreateWindowSurface(g_dpy, g_cfg, g_win, 0);
    if (!g_on || !eglMakeCurrent(g_dpy, g_on, g_on, g_ctx)) { fprintf(stderr, "d3d: no window surface (EGL error %#x)\n", eglGetError()); eglMakeCurrent(g_dpy, g_off, g_off, g_ctx); g_on = 0; return; }
    eglSwapInterval(g_dpy, 1);
}
/* The context serves one thread at a time, and only the thread that has it can let it go. A program may make its device on
   one and draw on another, so it is given back after each frame. A thread keeps it between its calls only while it draws a
   lot and alone: one that shows a loading screen may stop in the middle of its picture until the other has drawn. */
static pthread_mutex_t g_ctxm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_ctxc = PTHREAD_COND_INITIALIZER; static _Atomic int g_asked; static int g_who; static _Atomic int g_turns = 300; static _Thread_local int t_calls, t_before;   /* in this frame and the last */
int host_gl_take(void) {
    if (t_has) return 1;
    pthread_mutex_lock(&g_ctxm); g_asked++; if (g_held) g_turns = 300;
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 2; int late = 0;
    while (g_held && !late) late = pthread_cond_timedwait(&g_ctxc, &g_ctxm, &until);
    g_asked--; if (!g_held) { t_has = g_held = 1; int me = gettid(); if (g_who && g_who != me) g_turns = 300; g_who = me; }
    pthread_mutex_unlock(&g_ctxm);
    if (!t_has) { static int said; if (said++ < 4) fprintf(stderr, "d3d: two threads draw at once; one is left out (%d waits for %d)\n", gettid(), g_who); return 0; }
    EGLSurface s = g_on ? g_on : g_off; if (!eglMakeCurrent(g_dpy, s, s, g_ctx)) fprintf(stderr, "d3d: this thread cannot draw (EGL error %#x)\n", eglGetError());
    return 1;
}
void host_gl_give(int only_if_asked) {
    if (!t_has || (only_if_asked && !g_asked && g_turns <= 0 && t_before > 100 && ++t_calls)) return;
    t_calls++;
    eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    pthread_mutex_lock(&g_ctxm); t_has = g_held = 0; pthread_cond_signal(&g_ctxc); pthread_mutex_unlock(&g_ctxm);
}
/* The frame is in framebuffer 0 of the surface that was current when it was drawn. One that was drawn for a window that is gone is lost. */
double host_gl_show(void) {
    if (g_turns > 0) g_turns--; t_before = t_calls; t_calls = 0;
    double t0 = secs(); if (!g_vm) { glFlush(); return 0; }
    pthread_mutex_lock(&g_m);
    if (g_on && !g_new && g_front) {
        g_drawing = 1; pthread_mutex_unlock(&g_m); int ok = eglSwapBuffers(g_dpy, g_on); pthread_mutex_lock(&g_m); g_drawing = 0; pthread_cond_broadcast(&g_c);
        if (!ok) { fprintf(stderr, "d3d: a frame was not shown (EGL error %#x)\n", eglGetError()); g_new = 1; }
    }
    for (;;) {
        if (g_new) { take_window(); pthread_cond_broadcast(&g_c); }
        if (g_win && g_front) break;
        pthread_cond_wait(&g_c, &g_m);
    }
    pthread_mutex_unlock(&g_m);
    return secs() - t0;
}
#endif

/* ---- sound. The mixers fill buffers for Core Audio's queue; here a thread of the queue's own gives them to AAudio, which
   takes each as soon as there is room, and asks for them again. AAudio always gets two channels of floats. */
#define WAITING 64
struct AudioQueue { AudioQueueOutputCallback cb; void *ud; AudioStreamBasicDescription f; int rate; AAudioStream *out; AudioQueueBufferRef q[WAITING]; int n; _Atomic int run; int turns; pthread_mutex_t m; float *mix; int room; _Atomic uint64_t played; };
OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *f, AudioQueueOutputCallback cb, void *ud, void *loop, void *mode, uint32_t flags, AudioQueueRef *out) {
    (void)loop; (void)mode; (void)flags;
    AudioQueueRef q = calloc(1, sizeof *q); q->cb = cb; q->ud = ud; q->f = *f; q->rate = (int)f->mSampleRate; pthread_mutex_init(&q->m, 0); *out = q; return 0;
}
OSStatus AudioQueueAllocateBuffer(AudioQueueRef q, uint32_t n, AudioQueueBufferRef *b) { (void)q; *b = calloc(1, sizeof **b); (*b)->mAudioData = calloc(1, n); (*b)->mAudioDataByteSize = n; return 0; }
OSStatus AudioQueueEnqueueBuffer(AudioQueueRef q, AudioQueueBufferRef b, uint32_t n, const void *d) {
    (void)n; (void)d; pthread_mutex_lock(&q->m); int ok = q->n < WAITING; if (ok) q->q[q->n++] = b; pthread_mutex_unlock(&q->m); return ok ? 0 : -1;
}
static AAudioStream *open_sound(int rate) {
    AAudioStreamBuilder *b; AAudioStream *s = 0; if (AAudio_createStreamBuilder(&b)) return 0;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT); AAudioStreamBuilder_setChannelCount(b, 2); AAudioStreamBuilder_setSampleRate(b, rate);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY); AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    aaudio_result_t e = AAudioStreamBuilder_openStream(b, &s); AAudioStreamBuilder_delete(b);
    if (e) { fprintf(stderr, "sound: no output (%s)\n", AAudio_convertResultToText(e)); return 0; }
    int burst = AAudioStream_getFramesPerBurst(s), room = AAudioStream_setBufferSizeInFrames(s, burst * 4 > rate / 25 ? burst * 4 : rate / 25);   /* 40 ms */
    AAudioStream_requestStart(s); fprintf(stderr, "sound: %d Hz, %d frames at a time, room for %d\n", AAudioStream_getSampleRate(s), burst, room); return s;
}
static void close_sound(AudioQueueRef q) { if (q->out) { AAudioStream_requestStop(q->out); AAudioStream_close(q->out); q->out = 0; } }
static float *stereo(AudioQueueRef q, const void *d, int n) {
    int ch = (int)q->f.mChannelsPerFrame, bits = (int)q->f.mBitsPerChannel, fl = q->f.mFormatFlags & kAudioFormatFlagIsFloat; if (ch == 2 && fl && bits == 32) return (float *)d;
    if (n > q->room) q->mix = realloc(q->mix, (size_t)(q->room = n) * 8);
    for (int i = 0; i < n; i++) for (int c = 0; c < 2; c++) { int at = i * ch + (c < ch ? c : 0); q->mix[2 * i + c] = fl ? ((const float *)d)[at] : bits == 16 ? ((const int16_t *)d)[at] / 32768.f : bits == 8 ? (((const uint8_t *)d)[at] - 128) / 128.f : bits == 32 ? ((const int32_t *)d)[at] / 2147483648.f : 0; }
    return q->mix;
}
static void *sound_main(void *x) {
    AudioQueueRef q = x; double due = secs(); pthread_setname_np("sound"); int me = q->turns;
#define ON (q->run && q->turns == me)
    while (ON) {
        if (g_vm) {                                                  /* out of sight: silent, as the program itself waits */
            pthread_mutex_lock(&g_m); int was = 0;
            while (!g_front && ON) { if (!was++ && q->out) { AAudioStream_requestPause(q->out); fprintf(stderr, "sound: paused, the app is out of sight\n"); } pthread_cond_wait(&g_c, &g_m); }
            pthread_mutex_unlock(&g_m); if (was) { if (q->out) AAudioStream_requestStart(q->out); due = secs(); fprintf(stderr, "sound: playing again\n"); }
        }
        pthread_mutex_lock(&q->m); AudioQueueBufferRef b = q->n ? q->q[0] : 0; if (b) { q->n--; memmove(q->q, q->q + 1, q->n * sizeof *q->q); } pthread_mutex_unlock(&q->m);
        if (!b) { usleep(2000); continue; }
        int n = (int)(b->mAudioDataByteSize / q->f.mBytesPerFrame), at = 0; double now = secs(); if (due < now - .25) due = now; const float *d = stereo(q, b->mAudioData, n);
        while (q->out && at < n && ON) {
            aaudio_result_t k = AAudioStream_write(q->out, d + 2 * at, n - at, 250000000);
            if (k < 0) { fprintf(stderr, "sound: %s\n", AAudio_convertResultToText(k)); close_sound(q); } else at += k;     /* another output now: headphones, a speaker */
        }
        due += (double)n / q->rate;
        if (at < n) { double left = due - secs(); if (left > 0) usleep((useconds_t)(left * 1e6)); static _Atomic int tries; if (!q->out && !(tries++ % 25)) q->out = open_sound(q->rate); }   /* games time themselves by their sound: it goes on unheard */
        q->played += (uint64_t)n; q->cb(q->ud, q, b);                /* fills it again and gives it back */
    }
#undef ON
    if (!q->run || q->turns == me) close_sound(q);
    return 0;
}
OSStatus AudioQueueStart(AudioQueueRef q, const void *t) {
    (void)t; if (atomic_exchange(&q->run, 1)) return 0;
    q->turns++; pthread_t th; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 512 << 10); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &a, sound_main, q)) { q->run = 0; return -1; }
    return 0;
}
OSStatus AudioQueueStop(AudioQueueRef q, bool now) { (void)now; q->run = 0; pthread_mutex_lock(&g_m); pthread_cond_broadcast(&g_c); pthread_mutex_unlock(&g_m); return 0; }
#ifdef DAISY_HOST64
OSStatus AudioQueuePause(AudioQueueRef q) { return AudioQueueStop(q, true); }
OSStatus AudioQueueFreeBuffer(AudioQueueRef q, AudioQueueBufferRef b) { (void)q; free(b->mAudioData); free(b); return 0; }
OSStatus AudioQueueReset(AudioQueueRef q) { for (;;) { pthread_mutex_lock(&q->m); AudioQueueBufferRef b = q->n ? q->q[--q->n] : 0; pthread_mutex_unlock(&q->m); if (!b) return 0; q->cb(q->ud, q, b); } }
OSStatus AudioQueueDispose(AudioQueueRef q, bool now) { return AudioQueueStop(q, now); }      /* its thread may be about to look at it: the small record stays */
OSStatus AudioQueueGetCurrentTime(AudioQueueRef q, void *line, AudioTimeStamp *t, void *gap) { (void)line; (void)gap; t->mSampleTime = (double)q->played; t->mFlags = kAudioTimeStampSampleTimeValid; return 0; }
#endif

/* ---- the log: a file the app can share. The runtime writes straight into it, so a crash report is there even when the
   process is gone the next moment; a thread copies it to Android's own log. */
static void *log_main(void *path) {
    FILE *f = fopen(path, "r"); char line[2048]; size_t n = 0; if (!f) return 0;
    for (;;) {
        if (!fgets(line + n, (int)(sizeof line - n), f)) { clearerr(f); usleep(100000); continue; }
        n = strlen(line); if (line[n - 1] != '\n' && n < sizeof line - 1) continue;      /* the rest of it is still to come */
        line[strcspn(line, "\n")] = 0; n = 0; __android_log_write(ANDROID_LOG_INFO, "transplant", line);
    }
}
static void start_log(const char *root) {
    static char path[600]; char old[600]; snprintf(path, sizeof path, "%s/logs", root); mkdir(path, 0755);
    snprintf(old, sizeof old, "%s/logs/Previous.log", root); snprintf(path, sizeof path, "%s/logs/Current.log", root); rename(path, old);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644); if (fd < 0) return;
    dup2(fd, 1); dup2(fd, 2); close(fd); setvbuf(stdout, 0, _IOLBF, 0);
    pthread_t t; pthread_create(&t, 0, log_main, path); pthread_detach(t);
}

/* ---- the program */
#ifdef DAISY_HOST64
#include "run64.h"
#else
extern const char *pe2_program_exe, *pe2_gamedir_win;
void pe2_init(int argc, char **argv); void pe2_run(const char *exe);
void pe2_set_cwd_win(const char *path); void pe2_set_cmdline(const char *exe_win, int argc, char **argv);
static __thread jmp_buf t_exit; static __thread int t_armed; static uint32_t g_code;
void pe2_host_exit(uint32_t code, uint32_t caller) { (void)caller; if (t_armed) { g_code = code; longjmp(t_exit, 1); } pthread_exit(0); }
FROM_HOST int host_run(const char *root) {
    setenv("PE2_ROOT", root, 1);
    char *none[] = {(char *)pe2_program_exe, 0}; pe2_init(1, none); pe2_set_cwd_win(pe2_gamedir_win);
    char exe[512]; snprintf(exe, sizeof exe, "%s\\%s", pe2_gamedir_win, pe2_module_rel(pe2_program_exe)); pe2_set_cmdline(exe, 0, 0);
    host_status("Running"); t_armed = 1; if (!setjmp(t_exit)) pe2_run(pe2_program_exe); t_armed = 0;
    char said[80]; snprintf(said, sizeof said, "The game ended (code %u).", g_code); host_status(said); fflush(0); return (int)g_code;
}
#endif
static void *run_main(void *root) { pthread_setname_np("game"); host_run(root); tell("onEnd", ""); return 0; }

static void j_start(JNIEnv *e, jclass c, jstring root, jstring switches) {
    static char r[512]; (void)c; const char *s = (*e)->GetStringUTFChars(e, root, 0); snprintf(r, sizeof r, "%s", s); (*e)->ReleaseStringUTFChars(e, root, s);
    s = (*e)->GetStringUTFChars(e, switches, 0); char *all = strdup(s), *save = 0; (*e)->ReleaseStringUTFChars(e, switches, s);
    for (char *p = strtok_r(all, " \n", &save); p; p = strtok_r(0, " \n", &save)) { char *v = strchr(p, '='); if (v && (!strncmp(p, "PE2_", 4) || !strncmp(p, "W64_", 4) || !strncmp(p, "A64_", 4))) { *v = 0; setenv(p, v + 1, 1); } }
    free(all); start_log(r); const char *in = getenv("PE2_TOUCH_INPUT"); g_dinput = in && !strcmp(in, "dinput");
    pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 16 << 20); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_create(&t, &a, run_main, r);
}
static void j_window(JNIEnv *e, jclass c, jobject surface) {
    (void)c; ANativeWindow *w = surface ? ANativeWindow_fromSurface(e, surface) : 0;
    pthread_mutex_lock(&g_m); ANativeWindow *was = g_win; g_win = w; g_new = 1; pthread_cond_broadcast(&g_c);
    if (!w) while (g_drawing) pthread_cond_wait(&g_c, &g_m);         /* the window must not be drawn to once this returns */
    pthread_mutex_unlock(&g_m); if (was) ANativeWindow_release(was);
#ifdef DAISY_HOST64
    if (w) screen_sized();
#endif
}
static void j_front(JNIEnv *e, jclass c, jboolean on) { (void)e; (void)c; if (!on) { host_release_all(); pthread_mutex_lock(&g_padm); touch_reset(&g_pad); pthread_mutex_unlock(&g_padm); } pthread_mutex_lock(&g_m); g_front = on; pthread_cond_broadcast(&g_c); pthread_mutex_unlock(&g_m); }
static void j_key(JNIEnv *e, jclass c, jint vk, jint scan, jboolean down, jint ch) { (void)e; (void)c; host_key(vk, scan, down, ch); }
static void j_mouse(JNIEnv *e, jclass c, jint what, jfloat x, jfloat y) { (void)e; (void)c; host_mouse(what, x, y); }
static void j_turn(JNIEnv *e, jclass c, jfloat dx, jfloat dy) { (void)e; (void)c; host_turn(dx, dy); }
static void j_wheel(JNIEnv *e, jclass c, jint d) { (void)e; (void)c; host_wheel(d); }
static void j_pad(JNIEnv *e, jclass c, jint b, jint lt, jint rt, jfloat lx, jfloat ly, jfloat rx, jfloat ry) {
    (void)e; (void)c; xpad p = {.b = (uint16_t)b, .lt = (uint8_t)lt, .rt = (uint8_t)rt};
    touch_stick(lx, ly, &p.lx, &p.ly); touch_stick(rx, ry, &p.rx, &p.ry);
    pthread_mutex_lock(&g_padm); touch_publish(&g_pad, p, secs()); pthread_mutex_unlock(&g_padm);
}
static jboolean j_held(JNIEnv *e, jclass c) { (void)e; (void)c; return g_held != 0; }
FROM_HOST int host_attach(JNIEnv *e, jclass app) {
    static const JNINativeMethod all[] = {{"start", "(Ljava/lang/String;Ljava/lang/String;)V", j_start}, {"window", "(Landroid/view/Surface;)V", j_window}, {"front", "(Z)V", j_front},
        {"key", "(IIZI)V", j_key}, {"mouse", "(IFF)V", j_mouse}, {"turn", "(FF)V", j_turn}, {"wheel", "(I)V", j_wheel}, {"pad", "(IIIFFFF)V", j_pad}, {"held", "()Z", j_held}};
    (*e)->GetJavaVM(e, &g_vm); g_app = (*e)->NewGlobalRef(e, app); return (*e)->RegisterNatives(e, app, all, sizeof all / sizeof *all);
}

#ifndef DAISY_HOST64
uint32_t pe2_wic_create(void) { return 0; }                          /* no imaging component yet: runtime/wic.m */
#endif
