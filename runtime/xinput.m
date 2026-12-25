/* Games import XInput by ordinal as well as by name. Use the same controller
   mapping as the 64-bit runtime. Rumble is not implemented. */
#import <QuartzCore/QuartzCore.h>
#include "pe2.h"
#include "../w64/xpad.h"

double pe2_steered;      /* when player one last held a stick, for a finger that is the mouse (ios/user32_uikit.m) */
static uint32_t xi_state(uint32_t *a, int guide) {
    if (!a[1]) return 87;
    xpad *p = P(a[1] + 4);
    uint32_t status = xstate(a[0], P(a[1]), p, guide);
    if (!status && !a[0] && (abs(p->lx) > 8000 || abs(p->ly) > 8000 || abs(p->rx) > 8000 || abs(p->ry) > 8000))
        pe2_steered = CACurrentMediaTime();
    return status;
}

static uint32_t xi_caps(uint32_t *a) {
    if (!a[2] || a[0] >= 4 || (a[1] & ~1u)) return 87;
    uint32_t status = xstate(a[0], NULL, NULL, 0);
    if (status) return status;
    uint8_t *caps = P(a[2]);
    memset(caps,0,20);
    caps[0] = caps[1] = 1;
    const uint16_t pad[] = {0xf3ff,0xffff,0x7fff,0x7fff,0x7fff,0x7fff};
    memcpy(caps+4,pad,sizeof pad);
    return 0;
}

#define XI(D) \
NATIVE_ORD(D, XInputGetCapabilities, 4, 3) { return xi_caps(a); } \
NATIVE_ORD(D, XInputGetState, 2, 2) { return xi_state(a, 0); } \
NATIVE_ORD(D, XInputSetState, 3, 2) { return xstate(a[0], 0, 0, 0); } \
NATIVE_ORD(D, XInputGetStateEx, 100, 2) { return xi_state(a, 1); }

XI(XINPUT1_1) XI(XINPUT1_2) XI(XINPUT1_3) XI(XINPUT1_4) XI(XINPUT9_1_0)

#ifdef DAISY_TOUCH_CONTROLLER
/* DirectInput is opt-in so games that support both APIs don't get a duplicate pad. */
int pe2_di_pad(xpad *p) {
    static dispatch_once_t once;
    static BOOL enabled;
    dispatch_once(&once, ^{
        enabled = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"DaisyTouchInput"] isEqual:@"dinput"];
    });
    return enabled && (!p || xstate(0, NULL, p, 0) == 0);
}
#endif
