/* gdi32, dinput8, dsound, winmm, ole32/oleaut32, crypt32, psapi, avifil32 and advapi32 token calls for the client. */
#include "pe2.h"
#include "guest_launch.h"
#include "input.h"
#include "dinput_pad.h"
#include <TargetConditionals.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#if !TARGET_OS_IOS
#include <CoreGraphics/CoreGraphics.h>
#endif

#if !defined(PE2_GUI32) && !defined(PE2_IOS_GDI)   /* a program with a window interface gets the full gdi32 of the window layer (gui32_font.m or ios/gdi_uikit.m) */
/* ---------------- gdi32 (fonts/DIBs are rasterized by D3DX through these; minimal for now) ---------------- */
static uint32_t g_gdi = 0x00060000;
NATIVE(gdi32, GetDeviceCaps, 2) {
#if TARGET_OS_IOS
    uint32_t dw = 1024, dh = 768; pe2_display_size(&dw, &dh);
    switch (a[1]) { case 8: return dw; case 10: return dh; case 12: return 32; case 14: return 1;
                    case 88: case 90: return 96; case 116: return 60; case 24: return 0xffffffff; default: return 0; }
#else
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    switch (a[1]) { case 8: return b.size.width; case 10: return b.size.height; case 12: return 32; case 14: return 1;
                    case 88: case 90: return 96; case 116: return 60; case 24: return 0xffffffff; default: return 0; }
#endif
}
NATIVE(gdi32, CreateCompatibleDC, 1) { return ++g_gdi; }
/* stock pens, brushes and fonts: games ask for BLACK_BRUSH for a window class; a fixed handle per kind is enough */
NATIVE(gdi32, GetStockObject, 1) { return a[0] <= 19 ? 0x80000100u + a[0] : 0; }
NATIVE(gdi32, CreateCompatibleBitmap, 3) { return ++g_gdi; }
NATIVE(gdi32, CreateDIBSection, 6) {
    uint32_t *bi = P(a[1]); int32_t w = bi[1], h = bi[2]; uint32_t bpp = ((uint16_t *)bi)[7];
    if (h < 0) h = -h;
    uint32_t sz = ((w * bpp / 8 + 3) & ~3u) * h;
    void *bits = lo_alloc(sz ? sz : 4, 1);
    if (a[3]) *(uint32_t *)P(a[3]) = A32(bits);
    return ++g_gdi;
}
NATIVE(gdi32, CreateFontIndirectA, 1) { return ++g_gdi; }
NATIVE(gdi32, CreateFontIndirectW, 1) { return ++g_gdi; }
NATIVE(gdi32, CreateSolidBrush, 1) { return ++g_gdi; }
NATIVE(gdi32, DeleteDC, 1) { return 1; }
NATIVE(gdi32, DeleteObject, 1) { return 1; }
NATIVE(gdi32, SelectObject, 2) { return 0x00060000; }
NATIVE(gdi32, GetCurrentObject, 2) { return 0x00060000; }
NATIVE(gdi32, SetBkColor, 2) { return 0; }
NATIVE(gdi32, SetBkMode, 2) { return 1; }
NATIVE(gdi32, SetTextColor, 2) { return 0; }
NATIVE(gdi32, SetTextAlign, 2) { return 0; }
NATIVE(gdi32, SetMapMode, 2) { return 1; }
NATIVE(gdi32, SetStretchBltMode, 2) { return 1; }
NATIVE(gdi32, MoveToEx, 4) { return 1; }
NATIVE(gdi32, ExtTextOutA, 8) { return 1; }
NATIVE(gdi32, ExtTextOutW, 8) { return 1; }
NATIVE(gdi32, StretchBlt, 11) { return 1; }
NATIVE(gdi32, SetPixel, 4) { return 0; }
NATIVE(gdi32, GetPixel, 3) { return 0; }
NATIVE(gdi32, SetBitmapBits, 3) { return a[1]; }
NATIVE(gdi32, GetDIBits, 7) { return 0; }
NATIVE(gdi32, GetObjectA, 3) { if (a[2]) memset(P(a[2]), 0, a[1]); return a[1]; }
NATIVE(gdi32, GetObjectW, 3) { if (a[2]) memset(P(a[2]), 0, a[1]); return a[1]; }
static void tm_fill(uint32_t *t) { memset(t, 0, 56); t[0] = 16; t[1] = 13; t[2] = 3; t[5] = 8; t[6] = 16; t[7] = 400; }
NATIVE(gdi32, GetTextMetricsA, 2) { tm_fill(P(a[1])); return 1; }
NATIVE(gdi32, GetTextMetricsW, 2) { tm_fill(P(a[1])); return 1; }
NATIVE(gdi32, GetOutlineTextMetricsA, 3) { return 0; }
NATIVE(gdi32, GetGlyphOutlineA, 7) { return 0xffffffff; }
NATIVE(gdi32, GetGlyphOutlineW, 7) { return 0xffffffff; }
NATIVE(gdi32, GetCharacterPlacementA, 6) { return 0; }
NATIVE(gdi32, GetCharacterPlacementW, 6) { return 0; }
NATIVE(gdi32, GetFontLanguageInfo, 1) { return 0; }

#endif
/* ---------------- dinput8 ---------------- */
static const char *DI_M[] = {"QueryInterface", "AddRef", "Release", "CreateDevice", "EnumDevices", "GetDeviceStatus", "RunControlPanel",
                             "Initialize", "FindDevice", "EnumDevicesBySemantics", "ConfigureDevices"};
static const char *DID_M[] = {"QueryInterface", "AddRef", "Release", "GetCapabilities", "EnumObjects", "GetProperty", "SetProperty",
    "Acquire", "Unacquire", "GetDeviceState", "GetDeviceData", "SetDataFormat", "SetEventNotification", "SetCooperativeLevel",
    "GetObjectInfo", "GetDeviceInfo", "RunControlPanel", "Initialize", "CreateEffect", "EnumEffects", "GetEffectInfo",
    "GetForceFeedbackState", "SendForceFeedbackCommand", "EnumCreatedEffectObjects", "Escape", "Poll", "SendDeviceData",
    "EnumEffectsInFile", "WriteEffectToFile", "BuildActionMap", "SetActionMap", "GetImageInfo"};
typedef struct { uint32_t offset, data, time, sequence, app; } di_event;
enum { DI_QUEUE = 256 };
typedef struct { uint32_t vtbl, ref, kind, exclusive, acquired; int32_t lx, ly, lz; uint8_t lastbtn[8]; uint32_t seq;
    uint32_t size, offset[256]; /* canonical DIK / DIMOUSESTATE2 offset -> application offset */
    di_pad pad;
    di_event events[DI_QUEUE];
    uint32_t head, count;
} didev;
static uint32_t g_di_vt, g_did_vt;
NATIVE(dinput8, DirectInput8Create, 5) {
    if (!g_di_vt) g_di_vt = com_vtable("IDirectInput8A", DI_M, 11);
    *(uint32_t *)P(a[3]) = A32(com_new(g_di_vt, 16));
    return 0;
}
/* DirectInput 7 (Cave Story asks it for joysticks): IDirectInputA's eight methods are IDirectInput8A's first eight */
NATIVE(dinput, DirectInputCreateA, 4) {
    if (!g_di_vt) g_di_vt = com_vtable("IDirectInput8A", DI_M, 11);
    *(uint32_t *)P(a[2]) = A32(com_new(g_di_vt, 16));
    return 0;
}
COM_SELF(IDirectInput8A, 0xbf798030, 0x89521360, 0x5944e662)       /* IDirectInput8A, and IDirectInputA and 2A, whose methods it begins with */
COM(IDirectInput8A, AddRef, 1) { return ++((uint32_t *)P(a[0]))[1]; }
COM(IDirectInput8A, Release, 1) { return --((uint32_t *)P(a[0]))[1]; }
COM(IDirectInput8A, CreateDevice, 4) {
    if (!g_did_vt) g_did_vt = com_vtable("IDirectInputDevice8A", DID_M, 32);
    uint32_t *g = P(a[1]);
    didev *d = com_new(g_did_vt, sizeof(didev));
    d->kind = g[0] == 0x6F1D2B61 ? 1 : g[0] == 0x6F1D2B60 ? 2 : 0;    /* GUID_SysKeyboard / GUID_SysMouse */
    if (g[0] == pad_guid && pe2_di_pad(NULL)) { d->kind = 3; pad_init(&d->pad); }
    if (!d->kind) { fprintf(stderr, "pe2: dinput CreateDevice unknown guid %08x\n", g[0]); return 0x80040154; }
    *(uint32_t *)P(a[2]) = A32(d);
    return 0;
}
static void di_info(uint32_t *info, uint32_t kind, uint32_t size) {
    uint32_t guid[] = {kind == 1 ? 0x6f1d2b61 : 0x6f1d2b60, 0x11cfd5a0, 0x4544c7bf, 0x5453};
    if (kind == 3) guid[0] = pad_guid;
    memset(info, 0, size);
    info[0] = size;
    memcpy(info + 1, guid, 16); memcpy(info + 5, guid, 16);
    if (kind == 3) {
        info[9] = 0x215; /* DI8DEVTYPE_GAMEPAD, standard */
        strcpy((char *)(info + 10), "DAISY Gamepad");
        strcpy((char *)(info + 75), "DAISY Gamepad");
        if (size == 580) info[144] = 1 | (5u << 16); /* Generic Desktop, Game Pad */
        return;
    }
    info[9] = kind == 1 ? 0x413 : 0x212;
    strcpy((char *)(info + 10), kind == 1 ? "Keyboard" : "Mouse");
    strcpy((char *)(info + 75), kind == 1 ? "System Keyboard" : "System Mouse");
}
COM(IDirectInput8A, EnumDevices, 5) {
    if (!a[2]) return 0x80070057;
    if (getenv("PE2_INPUTLOG")) fprintf(stderr, "pe2: DInput enum class %u flags %#x\n", a[1], a[4]);
    if (a[4] & 0x100) return 0; /* DIEDFL_FORCEFEEDBACK */
    for (uint32_t kind = 1; kind <= 3; kind++) {
        if (kind == 3 && !pe2_di_pad(NULL)) continue;
        uint32_t cls = kind == 1 ? 3 : kind == 2 ? 2 : 4;
        if (a[1] && a[1] != cls && a[1] != (kind == 3 ? 0x15 : cls + 0x10)) continue;
        uint32_t *info = lo_alloc(580, 1);
        if (!info) return 0x8007000e;
        di_info(info, kind, 580);
        uint32_t args[] = {A32(info), a[3]};
        int more = pe2_callback(a[2], args, 2);
        lo_free(info);
        if (!more) break;
    }
    return 0;
}
COM(IDirectInput8A, GetDeviceStatus, 2) { return 0; }
COM(IDirectInput8A, RunControlPanel, 3) { return 0; }
COM(IDirectInput8A, Initialize, 3) { return 0; }
COM(IDirectInput8A, FindDevice, 4) { return 0x80040154; }                     /* DIERR_DEVICENOTREG */
COM(IDirectInput8A, EnumDevicesBySemantics, 6) { return 0; }                  /* no devices */
COM(IDirectInput8A, ConfigureDevices, 5) { return 0x80004001; }
COM_SELF(IDirectInputDevice8A, 0x54d41080, 0x5944e680, 0x5944e682, 0x57d7c6bc)     /* 8A, and the older A, 2A and 7A */
COM(IDirectInputDevice8A, AddRef, 1) { return ++((uint32_t *)P(a[0]))[1]; }
COM(IDirectInputDevice8A, Release, 1) { didev *d = P(a[0]); uint32_t r = --d->ref;
    if (!r && d->acquired) { d->acquired = 0; if (d->kind == 2) pe2_set_mouse_capture(0); }   /* only the last reference lets go of the mouse */
    return r; }
/* US enhanced keyboard. The DirectInput instance is the scan code, including
   the high bit for extended keys. Mouse button instances start over at zero. */
static const uint8_t di_keys[] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,
    33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,
    63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,87,88,
    0x9c,0x9d,0xb5,0xb7,0xb8,0xc5,0xc7,0xc8,0xc9,0xcb,0xcd,0xcf,0xd0,0xd1,0xd2,0xd3,0xdb,0xdc,0xdd
};
/* The names Windows has for them. Games show these on the screen. */
static const char *di_key_name(unsigned scan) {
    static const char *const low[] = {[1]="Esc","1","2","3","4","5","6","7","8","9","0","-","=","Backspace","Tab",
        "Q","W","E","R","T","Y","U","I","O","P","[","]","Enter","Ctrl","A","S","D","F","G","H","J","K","L",";","'","`","Shift","\\",
        "Z","X","C","V","B","N","M",",",".","/","Right Shift","Num *","Alt","Space","Caps Lock",
        "F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","Num Lock","Scroll Lock","Num 7","Num 8","Num 9","Num -",
        "Num 4","Num 5","Num 6","Num +","Num 1","Num 2","Num 3","Num 0","Num Del",[0x57]="F11","F12"};
    static const struct { uint8_t scan; const char *name; } high[] = {{0x9c,"Num Enter"},{0x9d,"Right Ctrl"},{0xb5,"Num /"},
        {0xb7,"Prnt Scrn"},{0xb8,"Right Alt"},{0xc5,"Pause"},{0xc7,"Home"},{0xc8,"Up"},{0xc9,"Page Up"},{0xcb,"Left"},{0xcd,"Right"},
        {0xcf,"End"},{0xd0,"Down"},{0xd1,"Page Down"},{0xd2,"Insert"},{0xd3,"Delete"},{0xdb,"Left Windows"},{0xdc,"Right Windows"},
        {0xdd,"Application"}};
    if (scan < sizeof low / sizeof *low) return low[scan];
    for (unsigned i = 0; i < sizeof high / sizeof *high; i++) if (high[i].scan == scan) return high[i].name;
    return NULL;
}
COM(IDirectInputDevice8A, GetCapabilities, 2) {
    uint32_t *c = P(a[1]); didev *d = P(a[0]);
    if (!a[1] || (c[0] != 44 && c[0] != 24)) return 0x80070057;
    memset(c + 1, 0, c[0] - 4);
    if (d->kind == 3) {
        c[1] = 1; c[2] = 0x215; c[3] = DI_AXES; c[4] = DI_BUTTONS; c[5] = 1;
        return 0;
    }
    c[1] = 5; c[2] = d->kind == 1 ? 0x413 : 0x212;
    c[3] = d->kind == 2 ? 3 : 0; c[4] = d->kind == 1 ? sizeof di_keys : 8;
    return 0;
}
static void di_pad_info(uint32_t *info, unsigned i) {
    static const char *axis[] = {"X Axis", "Y Axis", "Z Axis", "Z Rotation"};
    memset(info, 0, 316);
    info[0] = 316; info[1] = pad_object_guid(i);
    info[2] = 0x11cfc9f3; info[3] = 0x4544c7bf; info[4] = 0x5453;
    info[5] = pad_offset(i); info[6] = pad_type(i);
    if (i < DI_AXES) { info[7] = 0x100; strcpy((char *)(info+8), axis[i]); }
    else if (i == DI_POV) strcpy((char *)(info+8), "POV");
    else snprintf((char *)(info+8), 260, "Button %u", i-DI_BUTTON0);
}
static unsigned di_count(const didev *d) { return d->kind == 3 ? DI_OBJECTS : d->kind == 1 ? sizeof di_keys : 11; }
/* A DIDEVICEOBJECTINSTANCEA of a key, an axis or a button. i counts the device's objects, as EnumObjects gives them. */
static void di_object_info(const didev *d, uint32_t *info, unsigned i) {
    if (d->kind == 3) { di_pad_info(info, i); return; }
    int keyboard = d->kind == 1, axis = !keyboard && i < 3;
    unsigned type = axis ? 1 : 4, instance = keyboard ? di_keys[i] : axis ? i : i - 3;
    memset(info, 0, 316);
    info[0] = 316;
    info[1] = keyboard ? 0x55728220 : axis ? 0xa36d02e0 + i : 0xa36d02f0;
    info[2] = keyboard ? 0x11cfd33c : 0x11cfc9f3;
    info[3] = 0x4544c7bf; info[4] = 0x5453;
    info[5] = keyboard ? instance : axis ? i * 4 : 12 + instance;
    info[6] = (instance << 8) | type;
    info[7] = axis ? 0x100 : 0;
    if (keyboard) strcpy((char *)(info + 8), di_key_name(instance));
    else if (axis) snprintf((char *)(info + 8), 260, "%c Axis", 'X' + i);
    else snprintf((char *)(info + 8), 260, "Button %u", instance);
}
/* The object that an application names by its place in its own data (1) or by its type and number (2), or -1. */
static int di_find(const didev *d, uint32_t object, uint32_t how, uint32_t *info) {
    for (unsigned i = 0; how && i < di_count(d); i++) {
        di_object_info(d, info, i);
        if (how == 1 ? (d->size ? d->offset[info[5]] : info[5]) == object
                     : how == 2 && (info[6] >> 8) == (object >> 8 & 0xffff) && (info[6] & object & 255)) return (int)i;
    }
    return -1;
}
COM(IDirectInputDevice8A, EnumObjects, 4) {
    if (!a[1]) return 0x80070057;
    didev *d = P(a[0]);
    uint32_t *info = lo_alloc(316, 1); /* DIDEVICEOBJECTINSTANCEA */
    if (!info) return 0x8007000e;
    for (unsigned i = 0; i < di_count(d); i++) {
        di_object_info(d, info, i);
        if (a[3] && !(a[3] & info[6] & 255)) continue;
        uint32_t args[] = {A32(info), a[2]};
        if (!pe2_callback(a[1], args, 2)) break;
    }
    lo_free(info);
    return 0;
}
static uint32_t di_property(uint32_t *a, int set) {
    didev *d = P(a[0]);
    /* DIPROP_JOYSTICKID is zero-based. Returning success without writing it
       can make the game drop the device when it assigns pads to players. */
    if (d->kind == 3 && a[1] == 15 && !set) {
        uint32_t *prop = P(a[2]);
        if (!a[2] || prop[0] != 20 || prop[1] != 16) return 0x80070057;
        prop[4] = 0;
        return 0;
    }
    if (!set && a[1] == 20) {                            /* DIPROP_KEYNAME: a DIPROPSTRING, whose text is wide */
        uint32_t *prop = P(a[2]), info[79];
        if (!a[2] || prop[0] != 536 || prop[1] != 16) return 0x80070057;
        if (di_find(d, prop[2], prop[3], info) < 0) return 0x80070002;     /* DIERR_OBJECTNOTFOUND */
        const char *name = (const char *)(info + 8);
        uint16_t *to = (uint16_t *)(prop + 4);
        do *to++ = (uint8_t)*name; while (*name++);
        return 0;
    }
    if (!set && a[2] && *(uint32_t *)P(a[2]) == 536) return 0x80004001;     /* no other text, and not success with nothing written */
    if (d->kind != 3 || a[1] != 4) return 0; /* DIPROP_RANGE */
    uint32_t *h = P(a[2]);
    if (!a[2] || h[0] != 24 || h[1] != 16 || (set && (int32_t)h[4] >= (int32_t)h[5])) return 0x80070057;
    int matched = 0;
    for (unsigned i=0; i<DI_AXES; i++) {
        unsigned offset = d->size ? d->offset[pad_offset(i)] : pad_offset(i);
        if (h[3] && !(h[3] == 1 && h[2] == offset) && !(h[3] == 2 && (h[2] & 0xffffff) == pad_type(i))) continue;
        if (set) { d->pad.low[i] = h[4]; d->pad.high[i] = h[5]; }
        else { h[4] = d->pad.low[i]; h[5] = d->pad.high[i]; }
        matched = 1;
    }
    return matched ? 0 : 0x80070057;
}
COM(IDirectInputDevice8A, GetProperty, 3) { return di_property(a, 0); }
COM(IDirectInputDevice8A, SetProperty, 3) { return di_property(a, 1); }
COM(IDirectInputDevice8A, Acquire, 1) {
    didev *d = P(a[0]); if (d->acquired) return 1;   /* S_FALSE, no effect: pending motion must survive */
    d->acquired = 1;
    if (getenv("PE2_INPUTLOG")) fprintf(stderr, "pe2: DInput acquire kind %u exclusive %u\n", d->kind, d->exclusive);
    if (d->kind == 2) { if (d->exclusive && !getenv("PE2_NO_MOUSE_CAPTURE")) pe2_set_mouse_capture(1); pe2_mouse_dx = pe2_mouse_dy = pe2_mouse_dz = 0; }
    return 0;
}
COM(IDirectInputDevice8A, Unacquire, 1) { didev *d = P(a[0]); d->acquired = 0; if (d->kind == 2) pe2_set_mouse_capture(0); return 0; }
static void pump_if_main(void) { if (pthread_main_np()) pe2_pump_events(); }
COM(IDirectInputDevice8A, GetDeviceState, 3) {
    didev *d = P(a[0]); pump_if_main();
    if (!d->acquired) return 0x8007000C;           /* DIERR_NOTACQUIRED */
    if (!a[2] || !a[1] || (d->size && a[1] != d->size)) return 0x80070057;
    uint8_t *out = P(a[2]);
    if (d->kind == 3) {
        if (!d->size && a[1] != 80 && a[1] != 272) return 0x80070057;
        xpad p = {0};
        if (!pe2_di_pad(&p)) return 0x8007001e;
        uint32_t values[DI_OBJECTS];
        pad_values(&d->pad, p, values);
        memset(out, 0, a[1]);
        if (!d->size) memset(out+32, 0xff, 16);
        for (unsigned i=0; i<DI_OBJECTS; i++) {
            unsigned off = pad_offset(i);
            if (d->size) off = d->offset[off];
            if (off != UINT32_MAX) memcpy(out+off, values+i, i < DI_BUTTON0 ? 4 : 1);
        }
        return 0;
    }
    if (!d->size && a[1] > (d->kind == 1 ? 256 : 20)) return 0x80070057;
    memset(out, 0, a[1]);
    if (d->kind == 1) {
        if (!d->size) memcpy(out, pe2_dik, a[1]);
        else for (unsigned i = 0; i < 256; i++)
            if (d->offset[i] != UINT32_MAX) out[d->offset[i]] = pe2_dik[i];
    } else {
        int32_t axes[] = {pe2_mouse_dx, pe2_mouse_dy, pe2_mouse_dz};
        for (unsigned i = 0; i < 3; i++) {
            uint32_t off = d->size ? d->offset[4*i] : 4*i;
            if (off < a[1] && a[1] - off >= 4) memcpy(out + off, axes + i, 4);
        }
        pe2_mouse_dx = pe2_mouse_dy = pe2_mouse_dz = 0;
        for (unsigned i = 0; i < 8; i++) {
            uint32_t off = d->size ? d->offset[12+i] : 12+i;
            if (off < a[1]) out[off] = pe2_mouse_btn[i] | pe2_mouse_press[i];
            pe2_mouse_press[i] = 0;
        }
    }
    return 0;
}
/* Buffer the mapped events, including the original timestamp and sequence.
   DIGDD_PEEK must leave the same event available to the next read, even if
   a game reads only one axis at a time or a key is released in between. */
static void di_queue(didev *d, unsigned index, uint32_t value, uint32_t time) {
    uint32_t pos = d->size ? d->offset[index] : index;
    if (pos == UINT32_MAX) return;
    if (d->count == DI_QUEUE) {
        d->head = (d->head + 1) % DI_QUEUE;
        d->count--;
    }
    d->events[(d->head + d->count) % DI_QUEUE] = (di_event){pos, value, time, d->seq++, 0};
    d->count++;
}
COM(IDirectInputDevice8A, GetDeviceData, 5) {
    didev *d = P(a[0]); pump_if_main();
    if (!a[3] || (a[1] != 16 && a[1] != 20)) return 0x80070057;
    uint32_t *count = P(a[3]);
    if (!d->acquired) { *count = 0; return 0x8007000C; }
    uint32_t now = (uint32_t)(pe2_clock_ns() / 1000000);
    if (d->kind == 3) {
        xpad p = {0};
        if (!pe2_di_pad(&p)) return 0x8007001e;
        uint32_t values[DI_OBJECTS];
        pad_values(&d->pad, p, values);
        for (unsigned i=0; i<DI_OBJECTS; i++) if (values[i] != d->pad.last[i]) {
            di_queue(d, pad_offset(i), values[i], now);
            d->pad.last[i] = values[i];
        }
    } else if (d->kind == 1) {
        uint8_t sc; int down; uint32_t t, seq;
        while (pe2_dik_pop(&sc, &down, &t, &seq))
            di_queue(d, sc, down ? 0x80 : 0, now);
    } else {
        if (pe2_mouse_dx) di_queue(d, 0, pe2_mouse_dx, now);
        if (pe2_mouse_dy) di_queue(d, 4, pe2_mouse_dy, now);
        if (pe2_mouse_dz) di_queue(d, 8, pe2_mouse_dz, now);
        pe2_mouse_dx = pe2_mouse_dy = pe2_mouse_dz = 0;
        for (unsigned b = 0; b < 8; b++) {
            if (pe2_mouse_press[b] && !pe2_mouse_btn[b] && !d->lastbtn[b]) {
                di_queue(d, 12 + b, 0x80, now);
                d->lastbtn[b] = 0x80;
            } else if (pe2_mouse_btn[b] != d->lastbtn[b]) {
                di_queue(d, 12 + b, pe2_mouse_btn[b], now);
                d->lastbtn[b] = pe2_mouse_btn[b];
            }
            pe2_mouse_press[b] = 0;
        }
    }
    uint32_t n = *count < d->count ? *count : d->count;
    if (a[2]) for (unsigned i = 0; i < n; i++)
        memcpy((uint8_t *)P(a[2]) + i * a[1], &d->events[(d->head + i) % DI_QUEUE], a[1]);
    if (!(a[4] & 1)) {
        d->head = (d->head + n) % DI_QUEUE;
        d->count -= n;
    }
    *count = n;
    return 0;
}
COM(IDirectInputDevice8A, SetDataFormat, 2) {
    didev *d = P(a[0]);
    uint32_t *f = P(a[1]); /* DIDATAFORMAT, followed via rgodf by DIOBJECTDATAFORMAT entries */
    if (!a[1] || f[0] != 24 || f[1] != 16 || !f[3] || !f[4] || !f[5] || f[4] > 256)
        return 0x80070057;
    uint32_t map[256];
    memset(map, 0xff, sizeof map);
    for (unsigned i = 0; i < f[4]; i++) {
        const uint32_t *o = (const uint32_t *)P(f[5]) + 4*i;
        unsigned type = o[2] & 255, instance = (o[2] >> 8) & 0xffff;
        if (d->kind == 3) {
            unsigned j;
            for (j=0; j<DI_OBJECTS; j++) {
                if (!(type & pad_type(j) & 255) || map[pad_offset(j)] != UINT32_MAX) continue;
                if (instance != 0xffff && instance != (pad_type(j) >> 8)) continue;
                if (o[0] && *(uint32_t *)P(o[0]) != pad_object_guid(j)) continue;
                if (o[1] >= f[3] || f[3] - o[1] < (j < DI_BUTTON0 ? 4u : 1u)) return 0x80070057;
                map[pad_offset(j)] = o[1];
                break;
            }
            if (j == DI_OBJECTS && !(o[2] & 0x80000000u)) return 0x80070057;
            continue;
        }
        int axis = d->kind == 2 && (type & 3);
        unsigned base = d->kind == 1 || axis ? 0 : 12;
        unsigned limit = d->kind == 1 ? 256 : axis ? 3 : 8;
        unsigned width = axis ? 4 : 1;
        if (instance == 0xffff) {
            if (axis && o[0]) instance = *(uint32_t *)P(o[0]) - 0xa36d02e0;
            else for (instance = 0; instance < limit && map[base + instance * width] != UINT32_MAX; instance++) {}
        }
        if ((!axis && !(type & 12)) || instance >= limit) {
            if (o[2] & 0x80000000u) continue; /* DIDFT_OPTIONAL */
            return 0x80070057;
        }
        if (o[1] >= f[3] || f[3] - o[1] < width) return 0x80070057;
        map[base + instance * width] = o[1];
    }
    memcpy(d->offset, map, sizeof map);
    d->size = f[3];
    d->head = d->count = 0;
    if (getenv("PE2_INPUTLOG")) fprintf(stderr, "pe2: DInput kind %u format %u objects, %u bytes\n", d->kind, f[4], f[3]);
    return 0;
}
COM(IDirectInputDevice8A, SetEventNotification, 2) { return 0; }
COM(IDirectInputDevice8A, SetCooperativeLevel, 3) { didev *d = P(a[0]); d->exclusive = a[2] & 1; return 0; }
COM(IDirectInputDevice8A, GetDeviceInfo, 2) {
    uint32_t *info = P(a[1]);
    if (!a[1] || (info[0] != 580 && info[0] != 560)) return 0x80070057;
    di_info(info, ((didev *)P(a[0]))->kind, info[0]);
    return 0;
}
COM(IDirectInputDevice8A, GetObjectInfo, 4) {
    uint32_t info[79], *out = P(a[1]);
    if (!a[1] || (out[0] != 316 && out[0] != 292)) return 0x80070057;      /* 292: DirectX 3's, which ends after the name */
    if (di_find(P(a[0]), a[2], a[3], info) < 0) return 0x80070002;
    info[0] = out[0];
    memcpy(out, info, out[0]);
    return 0;
}
COM(IDirectInputDevice8A, Poll, 1) { pump_if_main(); return 1; }   /* DI_NOEFFECT */
/* keyboard and mouse have no force feedback: no effects to list or make (TrackMania asks EnumEffects at start-up; a
   missing method used to end the program) */
COM(IDirectInputDevice8A, RunControlPanel, 3) { return 0; }
COM(IDirectInputDevice8A, Initialize, 4) { return 0; }
COM(IDirectInputDevice8A, CreateEffect, 5) { if (a[3]) *(uint32_t *)P(a[3]) = 0; return 0x80004001; }   /* DIERR_UNSUPPORTED */
COM(IDirectInputDevice8A, EnumEffects, 4) { return 0; }
COM(IDirectInputDevice8A, GetEffectInfo, 3) { return 0x80040154; }
COM(IDirectInputDevice8A, GetForceFeedbackState, 2) { return 0x80004001; }
COM(IDirectInputDevice8A, SendForceFeedbackCommand, 2) { return 0x80004001; }
COM(IDirectInputDevice8A, EnumCreatedEffectObjects, 4) { return 0; }
COM(IDirectInputDevice8A, Escape, 2) { return 0x80004001; }
COM(IDirectInputDevice8A, SendDeviceData, 5) { return 0x80004001; }
COM(IDirectInputDevice8A, EnumEffectsInFile, 5) { return 0x80004001; }
COM(IDirectInputDevice8A, WriteEffectToFile, 5) { return 0x80004001; }
COM(IDirectInputDevice8A, BuildActionMap, 4) { return 0x80004001; }
COM(IDirectInputDevice8A, SetActionMap, 4) { return 0x80004001; }
COM(IDirectInputDevice8A, GetImageInfo, 2) { return 0x80004001; }

/* ---------------- winmm (waveOut has no device; DirectSound is in dsound.c) ---------------- */
NATIVE(winmm, timeGetTime, 0) { return (uint32_t)(pe2_clock_ns() / 1000000); }
NATIVE(winmm, timeBeginPeriod, 1) { return 0; }
NATIVE(winmm, timeEndPeriod, 1) { return 0; }
NATIVE(winmm, waveOutOpen, 6) { return 6; }
NATIVE(winmm, waveOutClose, 1) { return 6; }
NATIVE(winmm, waveOutPrepareHeader, 3) { return 6; }
NATIVE(winmm, waveOutUnprepareHeader, 3) { return 6; }
NATIVE(winmm, waveOutWrite, 3) { return 6; }
NATIVE(winmm, waveOutReset, 1) { return 6; }
NATIVE(winmm, waveOutPause, 1) { return 6; }
NATIVE(winmm, waveOutRestart, 1) { return 6; }
NATIVE(winmm, waveOutSetVolume, 2) { return 6; }
NATIVE(winmm, waveOutGetNumDevs, 0) { return 0; }
NATIVE(winmm, waveOutGetDevCapsA, 3) { return 2; }                    /* MMSYSERR_BADDEVICEID: no waveOut devices (sound goes through DirectSound/XAudio2) */
NATIVE(winmm, waveOutGetDevCapsW, 3) { return 2; }
NATIVE(winmm, waveOutGetErrorTextA, 3) { if (a[1] && a[2]) *(char *)P(a[1]) = 0; return 0; }
NATIVE(winmm, waveOutGetErrorTextW, 3) { if (a[1] && a[2]) *(uint16_t *)P(a[1]) = 0; return 0; }
NATIVE(user32, GetRawInputDeviceInfoA, 4) { return 0xffffffffu; }      /* no raw-input devices are listed, so none can be asked about */
NATIVE(user32, GetRawInputDeviceInfoW, 4) { return 0xffffffffu; }
NATIVE(winmm, mixerOpen, 5) { return 6; }
NATIVE(winmm, mixerClose, 1) { return 6; }
NATIVE(winmm, mixerGetDevCapsA, 3) { return 6; }
NATIVE(winmm, mixerGetLineInfoA, 3) { return 6; }
NATIVE(winmm, mixerGetLineControlsA, 3) { return 6; }
NATIVE(winmm, mixerGetControlDetailsA, 3) { return 6; }
NATIVE(winmm, mixerSetControlDetails, 3) { return 6; }

/* ---------------- ole32 / oleaut32 / crypt32 / psapi / avifil32 / advapi32 / dbghelp ---------------- */
NATIVE(ole32, CoInitialize, 1) { return 0; }
NATIVE(ole32, CoInitializeEx, 2) { return 0; }
NATIVE(ole32, CoUninitialize, 0) { return 0; }
extern uint32_t dxdiag_create(void);
NATIVE(ole32, CoCreateInstance, 5) {
    uint32_t *g = P(a[0]);
    static const uint32_t di8[] = {0x25e609e4, 0x11cfb259, 0x4544c7bf, 0x5453};
    if (!memcmp(g, di8, 16)) {
        static const uint32_t iid[] = {0xbf798030, 0x4da2483a, 0x645d99aa, 0x009736ed};
        if (!a[4] || !a[3]) return 0x80004003;
        *(uint32_t *)P(a[4]) = 0;
        if (a[1]) return 0x80040110;
        if (memcmp(P(a[3]), iid, 16)) {
            if (getenv("PE2_INPUTLOG")) fprintf(stderr, "pe2: unsupported DirectInput8 IID %08x\n", *(uint32_t *)P(a[3]));
            return 0x80004002;
        }
        uint32_t args[] = {0, 0x0800, a[3], a[4], 0};
        return n_dinput8_DirectInput8Create(args);
    }
    static const uint32_t ds[] = {0x47d4d946, 0x11cf62e8, 0x4544bc93, 0x5453};
    static const uint32_t ds8[] = {0x3901cc3f, 0x4fa484b5, 0x81aa35ba, 0x9ba0b872};
    extern uint32_t pe2_dsound_com_create(gp, gp, gp, int);
    if (!memcmp(g, ds8, 16) || !memcmp(g, ds, 16))
        return pe2_dsound_com_create(a[4], a[1], a[3], g[0] == ds8[0]);
    if (g[0] == 0xA65B8071) { *(uint32_t *)P(a[4]) = dxdiag_create(); return 0; }    /* CLSID_DxDiagProvider */
    extern uint32_t pe2_wic_create(void);   /* runtime/wic.m: the imaging factory (CLSID_WICImagingFactory, ...Factory2) */
    extern uint32_t pe2_xaudio2_object(const uint32_t *g);   /* runtime/xaudio32.c: XAudio2 2.0-2.7 */
    extern uint32_t pe2_xaudio2_effect(const uint32_t *g);
    { uint32_t x = pe2_xaudio2_object(g); if (!x) x = pe2_xaudio2_effect(g); if (x) { *(uint32_t *)P(a[4]) = x; return 0; } }
    if (g[0] == 0xcacaf262u || g[0] == 0x317d06e8u) { *(uint32_t *)P(a[4]) = pe2_wic_create(); return 0; } fprintf(stderr, "pe2: CoCreateInstance %08x not available\n", g[0]); *(uint32_t *)P(a[4]) = 0; return 0x80040154; }
NATIVE(ole32, StringFromGUID2, 3) {
    /* a null GUID reads as GUID_NULL: VLC formats one on its way out when the WASAPI device list is not there */
    static const uint8_t zero[16]; const uint8_t *g = a[0] ? P(a[0]) : zero; char t[48];
    if (!a[1] || a[2] < 39) return 0;
    snprintf(t, sizeof t, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", *(uint32_t *)g, *(uint16_t *)(g + 4), *(uint16_t *)(g + 6),
             g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    return u2w(t, P(a[1]), a[2]) + 1;
}
NATIVE_ORD(oleaut32, VariantInit, 8, 1) { memset(P(a[0]), 0, 16); return 0; }
NATIVE_ORD(oleaut32, VariantClear, 9, 1) { memset(P(a[0]), 0, 16); return 0; }
NATIVE(crypt32, CryptProtectData, 7) {
    uint32_t *in = P(a[0]), *out = P(a[6]); void *b = lo_alloc(in[0] ? in[0] : 1, 0); memcpy(b, P(in[1]), in[0]);
    out[0] = in[0]; out[1] = A32(b); return 1;
}
NATIVE(crypt32, CryptUnprotectData, 7) {
    uint32_t *in = P(a[0]), *out = P(a[6]); void *b = lo_alloc(in[0] ? in[0] : 1, 0); memcpy(b, P(in[1]), in[0]);
    out[0] = in[0]; out[1] = A32(b); if (a[1]) *(uint32_t *)P(a[1]) = 0; return 1;
}
NATIVE(psapi, EmptyWorkingSet, 1) { return 1; }
NATIVE(psapi, EnumProcesses, 3) {
    extern uint32_t pe2_pid_add;
    uint32_t ids[2] = {(uint32_t)getpid() + pe2_pid_add, pe2_launcher_pid()}, n = ids[1] && ids[1] != ids[0] ? 2 : 1;
    if (a[2]) *(uint32_t *)P(a[2]) = 4 * n;
    if (a[0]) { uint32_t *out = P(a[0]); for (uint32_t i = 0; i < n && i * 4 < a[1]; i++) out[i] = ids[i]; }
    return 1;
}
NATIVE(avifil32, AVIFileInit, 0) { return 0; }
NATIVE(avifil32, AVIFileExit, 0) { return 0; }
NATIVE(avifil32, AVIFileOpenA, 4) { return 0x80004005; }
NATIVE(avifil32, AVIFileCreateStreamA, 3) { return 0x80004005; }
NATIVE(avifil32, AVIMakeCompressedStream, 4) { return 0x80004005; }
NATIVE(avifil32, AVISaveOptions, 5) { return 0; }
NATIVE(avifil32, AVIStreamSetFormat, 4) { return 0x80004005; }
NATIVE(avifil32, AVIStreamWrite, 8) { return 0x80004005; }
NATIVE(advapi32, OpenProcessToken, 3) { *(uint32_t *)P(a[2]) = 0x00070000; return 1; }
NATIVE(advapi32, LookupPrivilegeValueA, 3) { memset(P(a[2]), 0, 8); return 1; }
NATIVE(advapi32, AdjustTokenPrivileges, 6) { return 1; }
NATIVE(dbghelp, EnumerateLoadedModules, 3) { return 1; }

/* dwmapi, for games too (not only the full window layer): a game that loads dwmapi.dll by name gets it */
/* desktop composition is off */
NATIVE(dwmapi, DwmIsCompositionEnabled, 1) { if (a[0]) *(uint32_t *)P(a[0]) = 0; return 0; }
NATIVE(dwmapi, DwmSetWindowAttribute, 4) { return 0x80263001; }   /* DWM_E_COMPOSITIONDISABLED */
NATIVE(dwmapi, DwmGetWindowAttribute, 4) { return 0x80263001; }
NATIVE(dwmapi, DwmGetColorizationColor, 2) { return 0x80263001; }
NATIVE(dwmapi, DwmExtendFrameIntoClientArea, 2) { return 0x80263001; }
NATIVE(dwmapi, DwmDefWindowProc, 5) { if (a[4]) *(uint32_t *)P(a[4]) = 0; return 0; }
NATIVE(dwmapi, DwmFlush, 0) { return 0; }
NATIVE(dwmapi, DwmEnableMMCSS, 1) { return 0; }   /* games ask for it by name and call it unchecked */
