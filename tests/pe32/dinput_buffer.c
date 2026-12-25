/* Isolate the native DirectInput methods from the host window and use a small
   guest memory window. No synthetic input leaves this process. */
#include <assert.h>
#include "../../runtime/pe2.h"
static _Alignas(16) uint8_t guest[16384];
#undef P
#define P(x) ((void *)(guest + (uint32_t)(x)))
#undef PE2_REG
#define PE2_REG(dll, nm, bytes, ord, fl) static uint64_t n_##dll##_##nm(uint32_t *a)
#define PE2_TEST_PAD
#include "../../runtime/client_misc.c"
static xpad pad;
int pe2_di_pad(xpad *out) { if (out) *out = pad; return 1; }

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

    // The names of keys: by place in the application's own data, by number, and by place before it chose a format.
    uint32_t *name = P(4096);
#define NAME(object, how) (memset(name, 0xaa, 536), name[0] = 536, name[1] = 16, name[2] = (object), name[3] = (how), \
                           (uint32_t)n_IDirectInputDevice8A_GetProperty((uint32_t[]){1024, 20, 4096}))
#define IS(text) (!memcmp(name + 4, u"" text, sizeof(u"" text)))
    assert(!NAME(4, 1) && IS("Right"));                     // the arrow, which this format puts at 4
    assert(!NAME(0, 1) && IS("Enter"));
    assert(NAME(1, 1) == 0x80070002 && NAME(0, 0) == 0x80070002);
    assert(!NAME(0x3904, 2) && IS("Space"));
    d->size = 0;
    assert(!NAME(1, 1) && IS("Esc"));
    assert(!NAME(0x2b, 1) && IS("\\"));
    assert(!NAME(0x53, 1) && IS("Num Del"));
    assert(!NAME(0x58, 1) && IS("F12"));
    for (unsigned i = 0; i < sizeof di_keys; i++) assert(!NAME(di_keys[i], 1) && *(uint16_t *)(name + 4));
    name[0] = 535;
    assert(n_IDirectInputDevice8A_GetProperty((uint32_t[]){1024, 20, 4096}));
    name[0] = 536;
    assert(n_IDirectInputDevice8A_GetProperty((uint32_t[]){1024, 14, 4096}));      // no text is not success
    name[0] = 316;
    assert(!n_IDirectInputDevice8A_GetObjectInfo((uint32_t[]){1024, 4096, 0x39, 1}));
    assert(name[5] == 0x39 && name[6] == 0x3904 && !strcmp((char *)(name + 8), "Space"));

    d->kind = 2;
    d->size = 0;
    assert(!n_IDirectInputDevice8A_GetObjectInfo((uint32_t[]){1024, 4096, 13, 1}) && !strcmp((char *)(name + 8), "Button 1"));
    pe2_mouse_dx = -12; pe2_mouse_dy = 9; pe2_mouse_press[0] = 1;
    assert((int32_t)read_one(1, 1).data == -12);
    assert((int32_t)read_one(0, 1).data == -12);
    assert(read_one(0, 1).data == 9);
    assert(read_one(0, 1).data == 0x80);
    assert(read_one(0, 1).data == 0);
    read_one(0, 0);
    d->kind = 3;
    pad_init(&d->pad);
    uint32_t *prop = P(256);
    memcpy(prop, (uint32_t[]){20,16,0,0,0xbad}, 20);
    assert(!n_IDirectInputDevice8A_GetProperty((uint32_t[]){1024,15,256}));
    assert(prop[4] == 0);
    prop[0] = 16;
    assert(n_IDirectInputDevice8A_GetProperty((uint32_t[]){1024,15,256}));
    uint32_t *caps = P(288);
    caps[0] = 44;
    assert(!n_IDirectInputDevice8A_GetCapabilities((uint32_t[]){1024,288}));
    assert(caps[2] == 0x215 && caps[3] == 4 && caps[4] == 12 && caps[5] == 1);
    read_one(0, 0);
    pad = (xpad){.lx = -32768, .ly = 32767, .rx=32767, .b=0x1009, .lt=255};
    assert(!n_IDirectInputDevice8A_GetDeviceState((uint32_t[]){1024,80,352}));
    uint32_t *joy = P(352);
    assert(!joy[0] && !joy[1] && joy[2] == 65535 && joy[5] == 32768);
    assert(joy[8] == 4500 && joy[9] == UINT32_MAX);
    assert(guest[352+48] == 128 && guest[352+54] == 128);
    // Custom positions for a button, the POV and a GUID-selected axis.
    memcpy(P(128), (uint32_t[]){24,16,1,12,3,160}, 24);
    *(uint32_t *)P(224) = 0xa36d02e0;
    memcpy(P(160), (uint32_t[]){0,0,4,0, 0,4,16,0, 224,8,0xffff03,0}, 48);
    assert(!n_IDirectInputDevice8A_SetDataFormat((uint32_t[]){1024,128}));
    memcpy(prop, (uint32_t[]){24,16,8,1,-1000,1000}, 24);
    assert(!n_IDirectInputDevice8A_SetProperty((uint32_t[]){1024,4,256}));
    assert(!n_IDirectInputDevice8A_GetDeviceState((uint32_t[]){1024,12,352}));
    assert(joy[0] == 128 && joy[1] == 4500 && (int32_t)joy[2] == -1000);
    preview = read_one(1,1);
    actual = read_one(0,1);
    assert(!memcmp(&preview,&actual,sizeof actual) && actual.offset == 8 && (int32_t)actual.data == -1000);
    assert(read_one(0,1).offset == 4);
    assert(read_one(0,1).data == 128);
    pad = (xpad){0};
    assert(read_one(0,1).data == 0 && read_one(0,1).data == UINT32_MAX);
    release = read_one(0,1);
    assert(release.offset == 0 && !release.data);
    read_one(0,0);
    *(uint32_t *)P(196) = 9;
    assert(n_IDirectInputDevice8A_SetDataFormat((uint32_t[]){1024,128}));
    puts("PASS: joystick ID, axes, range, POV, triggers, custom format and buffered gamepad events");
    puts("PASS: custom keyboard layout, stable peek and single-event mouse reads");
}
