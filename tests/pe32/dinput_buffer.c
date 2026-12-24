/* Isolate the native DirectInput methods from the host window and use a small
   guest memory window. No synthetic input leaves this process. */
#include <assert.h>
#include "../../runtime/pe2.h"
static _Alignas(16) uint8_t guest[16384];
#undef P
#define P(x) ((void *)(guest + (uint32_t)(x)))
#undef PE2_REG
#define PE2_REG(dll, nm, bytes, ord, fl) static uint64_t n_##dll##_##nm(uint32_t *a)
#include "../../runtime/client_misc.c"

uint8_t pe2_mouse_btn[8], pe2_mouse_press[8], pe2_dik[256];
int32_t pe2_mouse_dx, pe2_mouse_dy, pe2_mouse_dz;
static int pending;
void pe2_pump_events(void) {}
uint64_t pe2_clock_ns(void) { static uint64_t ticks; return ++ticks * 1000000; }
int pe2_dik_pop(uint8_t *sc, int *dn, uint32_t *t, uint32_t *s) {
    if (!pending) return 0;
    *sc = 0xcd; *dn = pending-- == 2; *t = 5; *s = 2 - pending;
    return 1;
}

static di_event read_one(int peek, unsigned expected) {
    uint32_t *count = P(64);
    *count = 1;
    uint32_t args[] = {1024, 20, 80, 64, peek};
    assert(!n_IDirectInputDevice8A_GetDeviceData(args));
    assert(*count == expected);
    return *(di_event *)P(80);
}
int main(void) {
    didev *d = P(1024);
    d->kind = d->acquired = 1;
    uint32_t fmt[] = {24, 16, 1, 8, 2, 160};
    uint32_t objs[] = {0, 4, 0xcd04, 0, 0, 0, 0x1c04, 0};
    memcpy(P(128), fmt, sizeof fmt);
    memcpy(P(160), objs, sizeof objs);
    assert(!n_IDirectInputDevice8A_SetDataFormat((uint32_t[]){1024, 128}));
    pe2_dik[0xcd] = 0x80;
    assert(!n_IDirectInputDevice8A_GetDeviceState((uint32_t[]){1024, 8, 200}));
    assert(!guest[200] && guest[204] == 0x80);
    pending = 2;
    di_event preview = read_one(1, 1), again = read_one(1, 1), actual = read_one(0, 1);
    assert(!memcmp(&preview, &again, sizeof preview) && !memcmp(&actual, &preview, sizeof actual));
    assert(actual.offset == 4 && actual.data == 0x80);
    di_event release = read_one(0, 1);
    assert(release.offset == 4 && !release.data && release.sequence == actual.sequence + 1);
    read_one(0, 0);

    d->kind = 2;
    d->size = 0;
    pe2_mouse_dx = -12; pe2_mouse_dy = 9; pe2_mouse_press[0] = 1;
    assert((int32_t)read_one(1, 1).data == -12);
    assert((int32_t)read_one(0, 1).data == -12);
    assert(read_one(0, 1).data == 9);
    assert(read_one(0, 1).data == 0x80);
    assert(read_one(0, 1).data == 0);
    read_one(0, 0);
    puts("PASS: custom keyboard layout, stable peek and single-event mouse reads");
}
