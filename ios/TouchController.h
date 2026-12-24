#pragma once
#include "../w64/xpad_state.h"

@class UIWindow, UIViewController;
void daisy_touch_install(UIWindow *window);
void daisy_touch_settings(UIViewController *over);    // the settings sheet, before a game runs
int daisy_covered(void);        // the settings sheet or the keyboard is up; DaisyCovered is posted when that changes
uint32_t daisy_touch_poll(xpad physical, uint32_t *packet, xpad *out);
