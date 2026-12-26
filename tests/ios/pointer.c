// A finger as a mouse, against a game that looks at the pointer and the button once a frame.
#include "../../w64/pointer_state.h"
#include <assert.h>
#include <stdio.h>

typedef struct { double x, y; int left, right; } Mouse;
static void apply(FingerMouse *f, Mouse *m) {
    for (int i = 0; i < f->n; i++) {
        FingerStep s = f->out[i];
        if (s.what == FingerPlace || s.what == FingerDrag) { m->x = s.x; m->y = s.y; }
        if (s.what == FingerTurn) { m->x += s.x; m->y += s.y; }
        if (s.what == FingerDown || s.what == FingerUp) *(s.button == 2 ? &m->right : &m->left) = s.what == FingerDown;
    }
    f->n = 0;
}
// 1 when the game saw the pointer over the button first, then the press there, then the release
static int clicked(int direct, double frame, double phase, double held, int fingers) {
    FingerMouse f = {0}; Mouse m = {10, 10, 0, 0}; int stage = 0; uint64_t shown = 100; double next = phase;
    for (double t = 0; t < 1; t += .001) {
        if (t >= .1 && t < .101) {
            if (direct) m = (Mouse){500, 300, 1, 0}; else { finger_begin(&f, 500, 300, 0, 0, t, shown); if (fingers == 2) finger_begin(&f, 520, 300, 0, 0, t, shown); }
        }
        if (t >= .1 + held && t < .101 + held) { if (direct) m.left = 0; else { finger_move(&f, 503, 302); finger_end(&f, t); } }
        if (!direct) { finger_tick(&f, t, shown); apply(&f, &m); }
        if (t >= next) {                                    // the game's frame: input first, the picture later
            next += frame; shown++;
            int over = m.x == 500 && m.y == 300, down = fingers == 2 ? m.right : m.left;
            assert(fingers == 1 || !m.left);
            if (stage == 0 && over && !down) stage = 1;
            if (stage == 1 && over && down) stage = 2;
            if (stage == 2 && !down) stage = 3;
        }
    }
    assert(!m.left && !m.right && f.phase == FingerIdle);
    return stage == 3;
}

int main(void) {
    int missed = 0, runs = 0;
    for (int fps = 20; fps <= 60; fps += 5) for (int i = 0; i < 10; i++) for (int ms = 2; ms < 200; ms += 22) {
        double frame = 1. / fps, phase = frame * i / 10; runs++;
        assert(clicked(0, frame, phase, ms / 1000., 1) && clicked(0, frame, phase, ms / 1000., 2));
        missed += !clicked(1, frame, phase, ms / 1000., 1);
    }
    assert(missed == runs);                                 // pressed as the finger lands, the pointer is never seen there first

    // A drag holds the button from where it began, and ends where the finger left
    FingerMouse f = {0}; Mouse m = {0};
    finger_begin(&f, 100, 100, 0, 0, 1, 0); apply(&f, &m); assert(m.x == 100 && !m.left);
    finger_move(&f, 104, 100); finger_tick(&f, 1.04, 0); apply(&f, &m); assert(m.left && m.x == 100);
    finger_move(&f, 160, 100); apply(&f, &m); assert(m.left && m.x == 160);
    assert(!finger_begin(&f, 300, 300, 0, 0, 1.2, 0));      // a second finger, too late for a right click
    finger_end(&f, 2); finger_tick(&f, 2, 0); apply(&f, &m); assert(!m.left && !m.right && m.x == 160);
    // Moved before the press was sent: down at the start, then on to the finger
    finger_begin(&f, 100, 100, 0, 0, 3, 0); finger_move(&f, 200, 100); f.n = 0; finger_tick(&f, 3.04, 0);
    assert(f.n == 2 && f.out[0].what == FingerDown && f.out[0].x == 100 && f.out[1].what == FingerDrag && f.out[1].x == 200);
    finger_cancel(&f); assert(f.out[2].what == FingerUp && f.phase == FingerIdle); f.n = 0;
    finger_begin(&f, 1, 1, 0, 0, 4, 0); f.n = 0; finger_cancel(&f); assert(!f.n);     // taken for a scroll: no click at all
    // Two quick taps are two clicks
    int downs = 0; finger_begin(&f, 5, 5, 0, 0, 5, 0); finger_end(&f, 5.01); finger_begin(&f, 5, 5, 0, 1, 5.02, 0); finger_end(&f, 5.03);
    for (double t = 5.03; t < 5.3; t += .008) finger_tick(&f, t, 0);
    for (int i = 0; i < f.n; i++) downs += f.out[i].what == FingerDown;
    assert(downs == 2 && f.phase == FingerIdle); f.n = 0;

    // The other finger is on the controls: a right click where the first one is, unless either finger moves
    m = (Mouse){0};
    finger_begin(&f, 50, 60, 0, 0, 5.4, 0); assert(finger_second(&f, 1, 5.42)); apply(&f, &m);
    finger_tick(&f, 5.5, 0); assert(!f.n); finger_end(&f, 5.5);
    finger_tick(&f, 5.51, 0); apply(&f, &m); assert(m.right && !m.left && m.x == 50);
    finger_tick(&f, 5.6, 0); apply(&f, &m); assert(!m.right && f.phase == FingerIdle);
    finger_begin(&f, 50, 60, 0, 0, 5.7, 0); assert(finger_second(&f, 1, 5.71)); finger_move(&f, 80, 60);
    finger_tick(&f, 5.75, 0); apply(&f, &m); assert(m.left && m.x == 80); finger_end(&f, 5.8); finger_tick(&f, 5.9, 0); apply(&f, &m); assert(!m.left && !m.right);
    finger_begin(&f, 50, 60, 0, 0, 5.91, 0); assert(finger_second(&f, 1, 5.92)); finger_second(&f, 0, 5.93); finger_end(&f, 5.94);
    finger_tick(&f, 5.95, 0); apply(&f, &m); assert(m.left && !m.right); finger_tick(&f, 5.99, 0); finger_tick(&f, 6.1, 0); apply(&f, &m);
    finger_begin(&f, 50, 60, 1, 0, 5, 0); assert(!finger_second(&f, 1, 5.3)); finger_cancel(&f); f.n = 0;     // it came later

    // The game holds the pointer: a drag is movement alone, a tap clicks where the pointer is
    m = (Mouse){400, 300, 0, 0};
    finger_begin(&f, 900, 50, 1, 0, 6, 0); apply(&f, &m); assert(m.x == 400);
    finger_move(&f, 912, 50); finger_tick(&f, 6.1, 0); apply(&f, &m); assert(m.x == 400 && !m.left);     // no jump by the slop
    finger_move(&f, 922, 45); apply(&f, &m); assert(m.x == 410 && m.y == 295 && !m.left);
    finger_end(&f, 6.2); finger_tick(&f, 6.3, 0); apply(&f, &m); assert(!m.left && f.phase == FingerIdle);
    finger_begin(&f, 900, 50, 1, 0, 7, 0); finger_end(&f, 7.05); finger_tick(&f, 7.06, 0); apply(&f, &m); assert(m.left && m.x == 410);
    finger_tick(&f, 7.2, 0); apply(&f, &m); assert(!m.left);

    // The game draws a pointer of its own and moves it by movement alone: 2 counts a pixel, stopping at the screen's edges.
    // It reads the mouse once a frame, and what came since the last time is one movement.
    for (int fps = 20; fps <= 60; fps += 10) for (int i = 0; i < 10; i++) for (int again = 0; again < 2; again++) {
        double frame = 1. / fps, next = frame * i / 10, dx = 0, dy = 0, px = 700, py = 90; uint64_t shown = 5;
        int down = 0, was = 0, presses = 0; f = (FingerMouse){0};
        for (double t = 0; t < 1; t += .001) {
            if (t >= .1 && t < .101) { finger_begin(&f, 512, 300, 1, 0, t, shown); f.reach = 1; }
            if (t >= .15 && t < .151) finger_end(&f, t);
            if (again && t >= .17 && t < .171) { finger_begin(&f, 40, 700, 1, 0, t, shown); f.reach = 1; }   // before the first is there
            if (again && t >= .2 && t < .201) finger_end(&f, t);
            finger_tick(&f, t, shown);
            for (int k = 0; k < f.n; k++) {
                FingerStep s = f.out[k];
                if (s.what == FingerHome) { dx -= 30000; dy -= 30000; }
                if (s.what == FingerReach) { dx += s.x * 2; dy += s.y * 2; }
                if (s.what == FingerDown || s.what == FingerUp) down = s.what == FingerDown;
            }
            f.n = 0;
            if (t >= next) {
                next += frame; shown++;
                px = fmax(1, fmin(1024, px + dx / 2)); py = fmax(1, fmin(768, py + dy / 2)); dx = dy = 0;
                if (down && !was) { presses++; assert(fabs(px - (again ? 40 : 512)) <= 1 && fabs(py - (again ? 700 : 300)) <= 1); }
                was = down;
            }
        }
        assert(presses == 1 && !down && f.phase == FingerIdle);
    }

    // ShowCursor, ClipCursor and SetCursorPos
    PointerSeen s = {0}; assert(pointer_mode(&s) == PointerFree);
    s.hidden = 1; assert(pointer_mode(&s) == PointerFree);                              // a controller game's menus
    s.clipped = 1; memcpy(s.clip, (int32_t[]){0, 0, 1280, 720}, 16); assert(pointer_mode(&s) == PointerConfined);
    memcpy(s.clip, (int32_t[]){640, 360, 641, 361}, 16); assert(pointer_mode(&s) == PointerLocked);
    memcpy(s.clip, (int32_t[]){639, 359, 641, 361}, 16); assert(pointer_mode(&s) == PointerLocked);   // SDL's relative mouse
    memcpy(s.clip, (int32_t[]){638, 358, 642, 362}, 16); assert(pointer_mode(&s) == PointerConfined);
    s.hidden = 0; assert(pointer_mode(&s) == PointerConfined);
    s.hidden = 1; s.clipped = 0; assert(pointer_mode(&s) == PointerFree);
    for (int i = 0; i < 3; i++) pointer_set(&s, 640, 360, 1 + i * .016);
    assert(pointer_mode(&s) == PointerFree); pointer_set(&s, 640, 361, 1.05); assert(pointer_mode(&s) == PointerLocked);
    pointer_set(&s, 640, 360, 60); assert(pointer_mode(&s) == PointerLocked);           // nobody moved the mouse for a while
    pointer_moved(&s, 61); pointer_moved(&s, 61.2); assert(pointer_mode(&s) == PointerLocked);
    pointer_moved(&s, 61.6); assert(pointer_mode(&s) == PointerFree);                   // it moves and is not put back: a menu
    for (int i = 0; i < 9; i++) pointer_set(&s, i * 50, 360, 70 + i * .016);
    assert(pointer_mode(&s) == PointerFree);

    int shift;
    assert(key_of_char('q', &shift) == 'Q' && !shift && key_of_char('?', &shift) == 0xbf && shift && key_of_char('`', &shift) == 0xc0 && !shift);
    assert(key_of_char('\n', &shift) == 13 && !key_of_char(0xe9, &shift) && !key_of_char(0, &shift) && char_with_shift('\'') == '"' && char_with_shift(0xe9) == 0xe9);
    printf("passed: %d taps, all clicked; pressed at once, the game never saw the pointer arrive first in %d\n", runs, missed);
}
