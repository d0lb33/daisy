/* The screen of a 64-bit program (included by android_host.c). It is as many lines high as W64_LINES says, 720 by default,
   and has the shape of the app's window; the phone's own scaler enlarges the picture. Direct3D (runtime/portable64) draws
   to the window with Vulkan, and takes a new one when the app was away. */
void user64_resized(void);
static double g_shape = 16 / 9.;
static int lines(void) { static int n; if (!n) { const char *v = getenv("W64_LINES"); n = v ? atoi(v) : 720; if (n < 240 || n > 4320) n = 720; } return n; }
int host_height(void) { return lines(); }
int host_width(void) { return 2 * (int)(lines() * g_shape / 2 + .5); }
static void tell_size(void) { JNIEnv *e = env(); if (e) (*e)->CallStaticVoidMethod(e, g_app, (*e)->GetStaticMethodID(e, g_app, "onSize", "(II)V"), host_width(), host_height()); }
static void screen_sized(void) {                                     /* the app has a window, of a size that may be new */
    pthread_mutex_lock(&g_m); int w = g_win ? ANativeWindow_getWidth(g_win) : 0, h = g_win ? ANativeWindow_getHeight(g_win) : 0; pthread_mutex_unlock(&g_m);
    static int was_w, was_h; if (w <= 0 || h <= 0 || (w == was_w && h == was_h)) return;
    was_w = w; was_h = h; int old = host_width(); g_shape = w > h ? (double)w / h : (double)h / w; if (host_width() != old) user64_resized(); tell_size();
}
/* The window to draw to, once there is one and the app is in sight; *turn changes when it is another. It is the caller's until host_window_done. */
void *host_window_take(int *turn, double *waited) {
    static int turns; double t0 = secs(); if (!g_vm) return 0;
    pthread_mutex_lock(&g_m);
    for (int said = 0; !(g_win && g_front); ) { if (!said++) fprintf(stderr, "app: out of sight, the program waits\n"); pthread_cond_wait(&g_c, &g_m); }
    if (g_new) { g_new = 0; turns++; } *turn = turns; g_drawing = 1; void *w = g_win; pthread_mutex_unlock(&g_m); if (waited) *waited = secs() - t0; return w;
}
void host_window_done(void) { pthread_mutex_lock(&g_m); g_drawing = 0; pthread_cond_broadcast(&g_c); pthread_mutex_unlock(&g_m); }
