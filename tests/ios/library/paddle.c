/* Paddle Test: the left stick or the D-pad of a controller moves the paddle. */
#include "kit.h"

void __stdcall entry(void) {
    open_game("Paddle Test"); say("test game: this is Paddle Test\n");
    int fast = within(GetCommandLineA(), "-fast"), at = WIDE / 2, x = WIDE / 2, y = 300, dx = 5, dy = 6; u32 score = 0, top = best(0), seen = 0;
    for (;;) {
        PAD p = {0}; int go = 0;
        if (!XInputGetState(0, &p)) go = p.lx / 2400 + (p.buttons & 8 ? 13 : 0) - (p.buttons & 4 ? 13 : 0);
        if (go && !seen) { seen = 1; say("test game: controller input arrived\n"); }
        at += go; if (at < 130) at = 130; if (at > WIDE - 130) at = WIDE - 130;
        for (int i = 0; i <= fast; i++) {
            x += dx; y += dy;
            if (x < 40 || x > WIDE - 60) dx = -dx, x += dx;
            if (y < 130) dy = -dy, y += dy;
            if (dy > 0 && y > 610 && y < 640 && x > at - 130 && x < at + 120) { dy = -dy; dx = (x - at) / 14 + (dx > 0 ? 1 : -1); score++; beep(); }
            if (y > HIGH) { top = best(score); score = 0; x = 200 + chance(800); y = 200; dy = 6; dx = chance(2) ? 5 : -5; }
        }
        CALL(dev, 43, 0, 0, 1, 0xff0b2a6b, 0, 0);
        box(20, 110, WIDE - 40, 8, 0xff5fa8ff); box(20, 110, 8, HIGH, 0xff5fa8ff); box(WIDE - 28, 110, 8, HIGH, 0xff5fa8ff);
        letters(180, 30, 10, 0xffffffff, "PADDLE TEST"); number(700, 30, 10, 0xffffd34d, score); letters(860, 30, 10, 0xff5fa8ff, "BEST"); number(1040, 30, 10, 0xff5fa8ff, top);
        box(at - 120, 630, 240, 22, 0xffffffff); box(x, y, 24, 24, 0xffffd34d);
        next_frame();
    }
}
