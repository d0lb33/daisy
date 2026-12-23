#pragma once
#include "../w64/xpad_state.h"
#include <math.h>
#include <string.h>

// Owned by the input bridge. The UI publishes, the game samples.
typedef struct {
    xpad touch, last;
    uint32_t packet;
    uint64_t reads;
    double pending[18];
} TouchState;

static inline unsigned touch_bits(xpad p) {
    return p.b | (p.lt ? 1u << 16 : 0) | (p.rt ? 1u << 17 : 0);
}

static inline void touch_publish(TouchState *s, xpad p, double now) {
    // Keep an unobserved tap through the next frame, never through cancellation.
    unsigned down = touch_bits(p) & ~touch_bits(s->touch);
    for (int i = 0; i < 18; ++i)
        if (down & (1u << i)) s->pending[i] = now + .12;
    s->touch = p;
}

static inline void touch_reset(TouchState *s) {
    s->touch = (xpad){0};
    memset(s->pending, 0, sizeof s->pending);
}

static inline xpad touch_sample(TouchState *s, xpad p, double now) {
    xpad t = s->touch;
    unsigned bits = touch_bits(t);
    for (int i = 0; i < 18; ++i) {
        if (s->pending[i] > now) bits |= 1u << i;
        s->pending[i] = 0;
    }
    p.b |= (uint16_t)bits;
    if (bits & (1u << 16)) p.lt = 255;
    if (bits & (1u << 17)) p.rt = 255;
    if (t.lx || t.ly) { p.lx = t.lx; p.ly = t.ly; }
    if (t.rx || t.ry) { p.rx = t.rx; p.ry = t.ry; }
    if (!s->reads++ || memcmp(&p, &s->last, sizeof p)) {
        ++s->packet;
        s->last = p;
    }
    return p;
}

// Unit-radius stick, UIKit coordinates. Preserve the angle beyond the rim.
static inline void touch_stick(double x, double y, int16_t *horizontal, int16_t *vertical) {
    double radius = hypot(x, y);
    double scale = radius <= .09 ? 0 : 32767 * (fmin(1, radius) - .09) / (.91 * radius);
    *horizontal = (int16_t)lround(x * scale);
    *vertical = (int16_t)lround(-y * scale);
}
