/* How a 64-bit program starts (included by android_host.c), in the order ios/AppHost64.m has. */
#include "w64/w64.h"
extern const w64_mod *const app_mods[]; extern const char *app_sub64, *app_args64;
int w64_map_images(char *err, size_t cap); void w64_main_service(void) __attribute__((weak));
FROM_HOST int host_run(const char *root) {
    char files[600]; snprintf(files, sizeof files, "%s/data", root); struct stat fs; if (stat(files, &fs) || !S_ISDIR(fs.st_mode)) snprintf(files, sizeof files, "%s", root);      /* the app keeps the game's files apart from its own */
    setenv("W64_ROOT", files, 1); if (*app_sub64) setenv("W64_SUB", app_sub64, 0); if (*app_args64) setenv("W64_ARGS", app_args64, 0);
    char tmp[600]; snprintf(tmp, sizeof tmp, "%s/tmp", root); mkdir(tmp, 0755); setenv("TMPDIR", tmp, 0); setenv("HOME", root, 0);
    char *av[64] = {"app.exe"}, *save = 0; int ac = 1; const char *extra = getenv("W64_ARGS"); char *copy = extra && *extra ? strdup(extra) : 0;
    for (char *p = copy ? strtok_r(copy, ",", &save) : 0; p && ac < 63; p = strtok_r(0, ",", &save)) av[ac++] = p;
    if (g_vm) { pthread_mutex_lock(&g_m); struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 5; int late = 0; while (!g_win && !late) late = pthread_cond_timedwait(&g_c, &g_m, &t); pthread_mutex_unlock(&g_m); screen_sized(); tell_size(); }     /* the program asks how large the screen is */
    static char said[2400]; if (w64_map_images(said, sizeof said)) { fprintf(stderr, "w64: %s\n", said); host_status(said); return 1; }
    int last = 0; while (app_mods[last + 1]) last++;
    w64_init(); w64_prepare(app_mods[last], ac, av);
    for (int i = 0; i < last; i++) if (w64_load(app_mods[i])) { snprintf(said, sizeof said, "%s could not be loaded.", app_mods[i]->name); host_status(said); return 1; }
    host_status("Running"); int r = w64_run(app_mods[last], ac, av); snprintf(said, sizeof said, "The game ended (code %d).", r); host_status(said); fflush(0); return r;
}
