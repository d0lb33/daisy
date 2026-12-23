#include "../../ios/TouchState.h"
#include <assert.h>

int main(void) {
    _Static_assert(sizeof(xpad) == 12, "XINPUT_GAMEPAD layout");
    TouchState state = {0};
    xpad idle = {0};
    touch_sample(&state, idle, 1);
    touch_sample(&state, idle, 2);
    assert(state.reads == 2 && state.packet == 1);

    // A held physical button and right stick survive left-stick touch input.
    xpad hardware = {.b = 0x2000, .lx = 42, .ry = -404, .rt = 170};
    xpad key = {.b = 0x1000, .lx = -1000, .lt = 255};
    touch_publish(&state, key, 3);
    xpad p = touch_sample(&state, hardware, 4);
    assert(p.b == 0x3000 && p.lt == 255 && p.rt == 170);
    assert(p.lx == -1000 && p.ry == -404 && state.packet == 2);
    touch_reset(&state);
    p = touch_sample(&state, hardware, 5);
    assert(!memcmp(&p, &hardware, sizeof p) && state.packet == 3);

    // Short taps survive exactly one read. Stale and cancelled taps do not.
    touch_publish(&state, key, 6);
    touch_publish(&state, idle, 6.01);
    p = touch_sample(&state, idle, 6.04);
    assert(p.b == key.b && p.lt == 255);
    assert(!touch_bits(touch_sample(&state, idle, 6.05)));
    touch_publish(&state, key, 7);
    touch_publish(&state, idle, 7.01);
    assert(!touch_bits(touch_sample(&state, idle, 8)));
    touch_publish(&state, key, 9);
    touch_reset(&state);
    assert(!touch_bits(touch_sample(&state, idle, 9.02)));

    int16_t x, y;
    touch_stick(.04, -.04, &x, &y);
    assert(x == 0 && y == 0);
    touch_stick(0, -1, &x, &y);
    assert(x == 0 && y == 32767);
    touch_stick(-2, 2, &x, &y);
    assert(x == y && x < -23000 && x > -23200);
}
