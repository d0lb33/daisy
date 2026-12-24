/* PE32 DirectInput gamepad. Keep DIJOYSTATE offsets internally, even when
   SetDataFormat asks for a compact layout with buttons in DWORD slots. */
#pragma once
#include "../w64/xpad_state.h"

#if defined(DAISY_TOUCH_CONTROLLER) || defined(PE2_TEST_PAD) || defined(__ANDROID__)
int pe2_di_pad(xpad *p);  /* NULL queries presence without consuming a tap */
#else
static inline int pe2_di_pad(xpad *p) { (void)p; return 0; }
#endif

enum { DI_AXES = 4, DI_BUTTONS = 12, DI_POV = 4, DI_BUTTON0 = 5, DI_OBJECTS = DI_BUTTON0 + DI_BUTTONS };
static const uint32_t pad_guid = 0x9bfe42da;
static const unsigned pad_axis[] = {0,4,8,20};  /* X,Y,Z,Rz */
static unsigned pad_offset(unsigned i) {
    return i < DI_AXES ? pad_axis[i] : i == DI_POV ? 32 : 48 + i - DI_BUTTON0;
}
static uint32_t pad_type(unsigned i) {
    if (i < DI_AXES) return (i << 8) | 2; /* DIDFT_ABSAXIS */
    if (i == DI_POV) return 16;
    return ((i-DI_BUTTON0) << 8) | 4;
}
static uint32_t pad_object_guid(unsigned i) {
    return i < DI_AXES ? 0xa36d02e0 + i : i == DI_POV ? 0xa36d02f2 : 0xa36d02f0;
}
typedef struct {
    int32_t low[DI_AXES], high[DI_AXES];
    uint32_t last[DI_OBJECTS];
} di_pad;
static void pad_init(di_pad *pad) {
    for (unsigned i=0; i<DI_AXES; i++) { pad->high[i] = 65535; pad->last[i] = 32768; }
    pad->last[DI_POV] = UINT32_MAX;
}
static void pad_values(const di_pad *pad, xpad p, uint32_t *values) {
    int32_t raw[] = {p.lx, -(int32_t)p.ly, p.rx, -(int32_t)p.ry};
    for (unsigned i=0; i<DI_AXES; i++) {
        int64_t range = (int64_t)pad->high[i] - pad->low[i];
        int32_t v = raw[i] < -32767 ? -32767 : raw[i] > 32767 ? 32767 : raw[i];
        values[i] = pad->low[i] + (range * (v + 32767) + 32767) / 65534;
    }
    /* Clockwise from north in hundredths of a degree. */
    static const int32_t hat[] = {-1,0,18000,-1,27000,31500,22500,-1,9000,4500,13500,-1,-1,-1,-1,-1};
    values[DI_POV] = hat[p.b & 15];
    static const unsigned buttons[DI_BUTTONS] = {0x1000,0x2000,0x4000,0x8000,256,512,0,0,32,16,64,128};
    for (unsigned i=0; i<DI_BUTTONS; i++)
        values[DI_BUTTON0+i] = (i == 6 ? p.lt > 30 : i == 7 ? p.rt > 30 : (p.b & buttons[i]) != 0) ? 128 : 0;
}
