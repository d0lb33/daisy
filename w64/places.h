/* The addresses of 64-bit games in the app that holds many. It learns which game it runs long after it has started, so until
   then it holds every address that a build puts modules at (tools/build_ios.py bases64), and that a program which cannot move
   has. Held addresses cost no memory. On an iPhone that is nearly all that is free, so a game's own library (its translated
   code, 90 MB and more) is loaded and signed in a part that is given back for it: places_open, then places_close. */
#pragma once
#include "vm_free.h"
#include <pthread.h>
#define PLACES_PAGE(n) (((uint64_t)(n) + 0x3fff) & ~0x3fffull)
static vmf_range g_held[2 * VMF_MAX]; static int g_nheld;
static vmf_range g_open; static pthread_mutex_t g_places = PTHREAD_MUTEX_INITIALIZER;

/* Takes what is free in [a, e). Neighbours become one: a module has to lie in a single one. */
static void places_take(uint64_t a, uint64_t e, uint64_t least) {
    static vmf_map now; vmf_scan(&now, a, least, 0);
    for (int i = 0; i < now.n && now.r[i].a < e; i++) {
        vmf_range r = {now.r[i].a, now.r[i].e < e ? now.r[i].e : e}; vm_address_t at = (vm_address_t)r.a;
        if (g_nheld >= 2 * VMF_MAX - 1 || vm_allocate(mach_task_self(), &at, (vm_size_t)(r.e - r.a), VM_FLAGS_FIXED) != KERN_SUCCESS) continue;
        for (int k = 0; k < g_nheld; ) {
            if (g_held[k].e == r.a) r.a = g_held[k].a; else if (g_held[k].a == r.e) r.e = g_held[k].e; else { k++; continue; }
            g_held[k] = g_held[--g_nheld]; k = 0;
        }
        g_held[g_nheld++] = r;
    }
}
/* Gives back room for `bytes`, at `best` if that is held: above the only 4 GB window a 32-bit game can have on an iPhone, and
   below the modules, which lie at the top. Without it, at the start of the largest part. */
static void places_open(uint64_t bytes, uint64_t best) {
    pthread_mutex_lock(&g_places);
    uint64_t n = PLACES_PAGE(bytes), at = 0; int from = -1;
    for (int k = 0; k < g_nheld && !g_open.e; k++) {
        if (best >= g_held[k].a && best < g_held[k].e && g_held[k].e - best >= n) { from = k; at = best; break; }
        if (g_held[k].e - g_held[k].a >= n && (from < 0 || g_held[k].e - g_held[k].a > g_held[from].e - g_held[from].a)) from = k, at = g_held[k].a;
    }
    if (from >= 0 && vm_deallocate(mach_task_self(), (vm_address_t)at, (vm_size_t)n) == KERN_SUCCESS) {
        vmf_range r = g_held[from]; g_held[from] = g_held[--g_nheld]; g_open = (vmf_range){at, at + n};
        if (at > r.a) g_held[g_nheld++] = (vmf_range){r.a, at};
        if (at + n < r.e) g_held[g_nheld++] = (vmf_range){at + n, r.e};
    } else if (g_nheld && !g_open.e) fprintf(stderr, "vm: no %llu MB to give back for a library\n", (unsigned long long)n >> 20);
    pthread_mutex_unlock(&g_places);
}
/* Holds again what is left of it. */
static void places_close(void) {
    pthread_mutex_lock(&g_places);
    if (g_open.e) places_take(g_open.a, g_open.e, 0x4000);
    g_open = (vmf_range){0, 0};
    pthread_mutex_unlock(&g_places);
}
