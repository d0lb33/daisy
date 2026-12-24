#pragma once
#ifdef DAISY_NOT_MAC
#include "xpad_state.h"
uint32_t xstate(uint32_t i, uint32_t *packet, xpad *out, int guide);   /* the app around the game says (runtime/android) */
#else
#import <GameController/GameController.h>
#include <string.h>

#include "xpad_state.h"
#ifdef DAISY_TOUCH_CONTROLLER
#include "../ios/TouchController.h"
#endif
static int16_t ax(float v) { return v <= -1 ? -32768 : v >= 1 ? 32767 : (int16_t)(v * 32767); }
static uint32_t xstate(uint32_t i, uint32_t *pkt, xpad *o, int guide) {
    if (i > 3) return 160; @autoreleasepool { NSArray *a = [GCController controllers]; GCExtendedGamepad *g = nil; uint32_t k = 0;
        for (GCController *c in a) if (c.extendedGamepad && k++ == i) { g = c.extendedGamepad; break; }
#ifdef DAISY_TOUCH_CONTROLLER
        // Player one is always present. Messaging a nil physical pad yields zero.
        if (!g && i != 0) return 1167;
#else
        if (!g) return 1167;
#endif
        static xpad last[4]; static uint32_t n[4]; xpad p; memset(&p, 0, sizeof p);
        p.b = (g.dpad.up.pressed ? 1 : 0) | (g.dpad.down.pressed ? 2 : 0) | (g.dpad.left.pressed ? 4 : 0) | (g.dpad.right.pressed ? 8 : 0) | (g.buttonMenu.pressed ? 16 : 0) | (g.buttonOptions.pressed ? 32 : 0) | (g.leftThumbstickButton.pressed ? 64 : 0) | (g.rightThumbstickButton.pressed ? 128 : 0)
            | (g.leftShoulder.pressed ? 0x100 : 0) | (g.rightShoulder.pressed ? 0x200 : 0) | (g.buttonA.pressed ? 0x1000 : 0) | (g.buttonB.pressed ? 0x2000 : 0) | (g.buttonX.pressed ? 0x4000 : 0) | (g.buttonY.pressed ? 0x8000 : 0);
        if (guide && g.buttonHome.pressed) p.b |= 0x400;
        p.lt = g.leftTrigger.value * 255; p.rt = g.rightTrigger.value * 255; p.lx = ax(g.leftThumbstick.xAxis.value); p.ly = ax(g.leftThumbstick.yAxis.value); p.rx = ax(g.rightThumbstick.xAxis.value); p.ry = ax(g.rightThumbstick.yAxis.value);
#ifdef DAISY_TOUCH_CONTROLLER
        if (i == 0) return daisy_touch_poll(p, pkt, o);
#endif
        if (memcmp(&p, &last[i], sizeof p)) { last[i] = p; n[i]++; } if (pkt) *pkt = n[i]; if (o) *o = p; return 0; } }
#endif
