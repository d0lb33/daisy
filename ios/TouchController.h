#pragma once
#include "../w64/xpad_state.h"

@class UIWindow;
void daisy_touch_install(UIWindow *window);
void daisy_frame_shown(void);   // the renderer calls this for each frame it presents
uint32_t daisy_touch_poll(xpad physical, uint32_t *packet, xpad *out);
