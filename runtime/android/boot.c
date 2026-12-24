/* The way into a game on Android. Translated code sees 4 GB of memory at 32-bit addresses, and the runtime's own data must be
   in it too. On a Mac the program's image is mapped there a second time; Android cannot do that, but its loader can put a
   library at an address of our choice. So this small library reserves the 4 GB and has the game loaded inside them. */
#include <android/dlext.h>
#include <dlfcn.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>

#define WINDOW 0x100000000ull
#define PLACE 0xa0000000ull                   /* PE2_HOSTALIAS (runtime/pe2.h) */

void *boot_load(const char *path, char *err, size_t cap) {
    static void *game;
    if (game) return game;
#ifdef BOOT_PLAIN                             /* a 64-bit program needs none of this */
    if (!(game = dlopen(path, RTLD_NOW | RTLD_LOCAL))) snprintf(err, cap, "%s", dlerror());
    return game;
#endif
    uint8_t *got = mmap(0, 2 * WINDOW, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (got == MAP_FAILED) { snprintf(err, cap, "This device has no 8 GB of free addresses."); return 0; }
    uint8_t *base = (uint8_t *)(((uintptr_t)got + WINDOW - 1) & ~(uintptr_t)(WINDOW - 1));
    if (base > got) munmap(got, base - got);
    if (base < got + WINDOW) munmap(base + WINDOW, got + WINDOW - base);
    android_dlextinfo x = {.flags = ANDROID_DLEXT_RESERVED_ADDRESS, .reserved_addr = base + PLACE, .reserved_size = WINDOW - PLACE};
    game = android_dlopen_ext(path, RTLD_NOW | RTLD_LOCAL, &x);
    if (!game) snprintf(err, cap, "%s", dlerror());
    return game;
}

#ifdef BOOT_TOOL       /* the same from a shell, with no app and no screen: boot libgame.so ROOT */
int main(int argc, char **argv) {
#ifdef BOOT_PLAIN
    mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE);      /* as the app's manifest does: Windows programs take a handle with high bits for an error */
#endif
    char err[400]; void *g = argc > 2 ? boot_load(argv[1], err, sizeof err) : 0;
    if (!g) { fprintf(stderr, "boot: %s\n", argc > 2 ? err : "boot libgame.so ROOT"); return 1; }
    int (*run)(const char *) = (int (*)(const char *))dlsym(g, "host_run"); return run(argv[2]);
}
#else
#include <jni.h>
JNIEXPORT jstring JNICALL Java_app_transplant_Game_load(JNIEnv *e, jclass c, jstring path) {
    char err[400]; const char *p = (*e)->GetStringUTFChars(e, path, 0); void *g = boot_load(p, err, sizeof err); (*e)->ReleaseStringUTFChars(e, path, p);
    if (!g) return (*e)->NewStringUTF(e, err);
    int (*attach)(JNIEnv *, jclass) = (int (*)(JNIEnv *, jclass))dlsym(g, "host_attach");
    return attach && !attach(e, c) ? 0 : (*e)->NewStringUTF(e, "The game library has no way in.");
}
#endif
