// The desktop size a game is told (ios/desktop.h), for the screens of real devices, either way up.
#include <stdio.h>
#include "../../ios/desktop.h"
static int bad;
static void expect(double w, double h, uint32_t ww, uint32_t hh) {
    for (int turn = 0; turn < 2; turn++) {
        uint32_t x = 0, y = 0;
        daisy_desktop_size(turn ? h : w, turn ? w : h, &x, &y);
        if (x != ww || y != hh) { printf("%gx%g: %ux%u, expected %ux%u\n", w, h, x, y, ww, hh); bad = 1; }
    }
}
int main(void) {
    expect(466, 678, 1024, 768);      // iPhone Duo, closed
    expect(402, 874, 1280, 720);      // iPhone
    expect(1024, 1366, 1024, 768);    // iPad 13-inch
    expect(1920, 1200, 1280, 800);
    expect(0, 0, 1024, 768);
    return bad;
}
