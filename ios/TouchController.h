#pragma once
#include "../w64/xpad_state.h"

@class UIWindow;
void daisy_touch_install(UIWindow *window);
int daisy_covered(void);        // the settings sheet or the keyboard is up; DaisyCovered is posted when that changes
uint32_t daisy_touch_poll(xpad physical, uint32_t *packet, xpad *out);
