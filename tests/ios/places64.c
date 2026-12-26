/* places64 <90 MB library>: with as few free addresses as an iPhone app has (about 5 GB below 0x7180000000), the app that holds
   many games can load a game's library, and the modules and a 32-bit game's 4 GB window still have their places. */
#include "../../w64/places.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define FLOOR 0x7000000000ull
#define TOP 0x7180000000ull
#define MUST(ok, ...) do { if (!(ok)) { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); _exit(1); } } while (0)
static int held(uint64_t a, uint64_t e) { for (int k = 0; k < g_nheld; k++) if (a >= g_held[k].a && e <= g_held[k].e) return 1; return 0; }

int main(int argc, char **argv) {
    MUST(argc == 2, "usage");
    /* everything else is taken: all that is free but this window and holes too small for a library */
    for (int again = 0; again < 40; again++) {
        static vmf_map m; int took = 0; vmf_scan(&m, 0x100000000ull, 48 << 20, 0);
        for (int i = 0; i < m.n; i++) for (uint64_t a = m.r[i].a; a < m.r[i].e; ) {
            uint64_t e = m.r[i].e; if (a >= FLOOR && a < TOP) { a = TOP; continue; } if (a < FLOOR && e > FLOOR) e = FLOOR;
            if (e - a > 1ull << 40) e = a + (1ull << 40);
            vm_address_t at = (vm_address_t)a; if (vm_allocate(mach_task_self(), &at, (vm_size_t)(e - a), VM_FLAGS_FIXED) == KERN_SUCCESS) took = 1; a = e;
        }
        if (!took) break;
    }
    static vmf_map m; vmf_scan(&m, 0x100000000ull, 48 << 20, 0);
    static char t[4096]; vmf_text(t, sizeof t, &m, " ");
    if (m.n != 1 || m.r[0].a != FLOOR || m.r[0].e != TOP) { printf("skipped: free is %s\n", t); return 0; }

    places_take(0x7040000000, TOP, 1 << 20);
    MUST(g_nheld == 1, "%d parts are held", g_nheld);
    vm_address_t rest = FLOOR; vm_allocate(mach_task_self(), &rest, 0x40000000 - (32 << 20), VM_FLAGS_FIXED);    /* the system has that */
    MUST(!dlopen(argv[1], RTLD_NOW), "the library loaded while all was held: this test shows nothing");
    const char *why = dlerror(); MUST(strstr(why, "vm_allocate") || strstr(why, "mmap"), "another reason: %s", why);

    /* room for the library once is too little: the file is mapped as a whole before it gets its own place */
    places_open(100 << 20, 0x7100000000); MUST(!dlopen(argv[1], RTLD_NOW) && strstr(why = dlerror(), "vm_allocate(size="), "with room for one: %s", why); places_close();

    /* opened and closed without use, as after signing, it is as before */
    places_open(200 << 20, 0x7100000000); MUST(g_nheld == 2 && !held(0x7100000000, 0x7100004000), "nothing was given back");
    places_open(200 << 20, 0x7100000000); MUST(g_nheld == 2, "a second time gave more");
    places_close(); places_close(); MUST(g_nheld == 1 && held(0x7040000000, TOP), "it is not whole again: %d", g_nheld);

    places_open(2 * (90 << 20) + (64 << 20), 0x7100000000);
    void *lib = dlopen(argv[1], RTLD_NOW); MUST(lib, "%s", dlerror());
    places_close();
    Dl_info di; uint64_t at = (uint64_t)(uintptr_t)dlsym(lib, "places_mark"); MUST(at && dladdr((void *)at, &di), "no symbol");
    uint64_t lo = (uint64_t)(uintptr_t)di.dli_fbase;
    MUST(lo >= 0x7100000000 && lo < 0x7100000000 + (244 << 20), "it is at %#llx", lo);
    MUST(*(const char *)(uintptr_t)at == 7 && held(0x7110000000, TOP) && held(0x7040000000, 0x7100000000), "the modules' places are not held");
    /* a 32-bit game: all goes, and its window fits below the library */
    for (int k = 0; k < g_nheld; k++) vm_deallocate(mach_task_self(), (vm_address_t)g_held[k].a, (vm_size_t)(g_held[k].e - g_held[k].a));
    vm_deallocate(mach_task_self(), FLOOR, 0x40000000 - (32 << 20));
    vm_address_t win = 0x7000000000; MUST(vm_allocate(mach_task_self(), &win, (vm_size_t)1 << 32, VM_FLAGS_FIXED) == KERN_SUCCESS, "no window");
    printf("places: passed\n");
    return 0;
}
