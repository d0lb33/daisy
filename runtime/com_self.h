/* QueryInterface for an object with one interface. A program may ask an object for the interface it already is, and
 * takes a "no" to mean that the object does not work. Yes to IUnknown and to the IDs given (the first word of each),
 * with a reference more; no to all others, with a null pointer. Included by pe2.h and by w64/d9compat.h. */
#pragma once
#include <string.h>
#ifdef DAISY_W64
#define COM_ARGS const gp
#else
#define COM_ARGS gp
#endif
#define COM_SELF(iface, ...)                                                                                      \
    static uint64_t n_##iface##_AddRef(COM_ARGS *a);                                                               \
    COM(iface, QueryInterface, 3) {                                                                               \
        const uint32_t ids[] = {__VA_ARGS__}, *g = a[1] ? (const uint32_t *)P(a[1]) : 0;                          \
        if (!g || !a[2]) return 0x80004003u;                                                                      \
        int yes = !g[0] && !g[1] && g[2] == 0xc0 && g[3] == 0x46000000;                                           \
        for (unsigned i = 0; i < sizeof ids / sizeof *ids; i++) yes |= g[0] == ids[i];                            \
        if (!yes) { memset(P(a[2]), 0, sizeof(gp)); return 0x80004002u; }                                         \
        PUTOBJ(a[2], a[0]); n_##iface##_AddRef(a); return 0;                                                      \
    }
