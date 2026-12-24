/* Games import XInput by ordinal as well as by name. Use the same controller
   mapping as the 64-bit runtime. Rumble is not implemented. */
#include "pe2.h"
#ifdef DAISY_NOT_MAC
#include "../w64/xpad_state.h"
uint32_t xstate(uint32_t i, uint32_t *packet, xpad *out, int guide);      /* runtime/android/android_host.c */
#else
#include "../w64/xpad.h"
#endif

static uint32_t xi_state(uint32_t *a, int guide) {
    if (!a[1]) return 87;
    return xstate(a[0], P(a[1]), P(a[1] + 4), guide);
}

#define XI(D) \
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
