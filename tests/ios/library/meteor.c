/* Meteor Test: A and D or the arrow keys move the ship. It has no controller support, so its package asks for keys. */
#include "kit.h"

void __stdcall entry(void) {
    open_game("Meteor Test"); say("test game: this is Meteor Test\n");
    int at = WIDE / 2, x[9], y[9], v[9]; u32 score = 0, top = best(0), seen = 0; seed = GetTickCount();
    for (int i = 0; i < 9; i++) x[i] = 40 + chance(1160), y[i] = -(int)chance(700), v[i] = 4 + chance(5);
    for (;;) {
        int go = (GetAsyncKeyState('D') < 0 || GetAsyncKeyState(0x27) < 0) - (GetAsyncKeyState('A') < 0 || GetAsyncKeyState(0x25) < 0);
        if (go && !seen) { seen = 1; say("test game: keyboard input arrived\n"); }
        at += 12 * go; if (at < 50) at = 50; if (at > WIDE - 50) at = WIDE - 50;
        CALL(dev, 43, 0, 0, 1, 0xff3a1020, 0, 0);
        for (int i = 0; i < 9; i++) {
            y[i] += v[i];
            if (y[i] > HIGH) y[i] = 60 - (int)chance(200), x[i] = 40 + chance(1160), v[i] = 4 + chance(5) + score / 20, score++;
            if (y[i] > 570 && y[i] < 650 && x[i] > at - 80 && x[i] < at + 40) { beep(); top = best(score); score = 0; for (int k = 0; k < 9; k++) y[k] = -(int)chance(700); }
            box(x[i], y[i], 40, 40, 0xffff8a3c); box(x[i] + 8, y[i] + 8, 12, 12, 0xff8c3a10);
        }
        box(at - 40, 630, 80, 16, 0xff7df0c0); box(at - 12, 604, 24, 26, 0xff7df0c0);
        box(0, 0, WIDE, 100, 0xff24080f);
        letters(180, 26, 10, 0xffffffff, "METEOR TEST"); number(700, 26, 10, 0xffff8a3c, score); letters(860, 26, 10, 0xffd98ba0, "BEST"); number(1040, 26, 10, 0xffd98ba0, top);
        next_frame();
    }
}
