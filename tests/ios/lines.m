// Drives daisy_next_lines (ios/PerfMonitor.m) with five-second windows; one failed expectation ends the test.
#include "PerfMonitor.h"
#include <stdio.h>
#include <stdlib.h>
int pe2_resting(int which) { return -1; }
void pe2_spin_times(double *t) { t[0] = t[1] = t[2] = 0; }
static void want(const char *what, int got, int expected) { if (got != expected) { fprintf(stderr, "%s: %d, not %d\n", what, got, expected); exit(1); } }
static int run(int lines, int most, double busy, double fps, uint32_t mb, int windows, daisy_steps *s) { while (windows--) lines = daisy_next_lines(lines, most, busy, fps, mb, s); return lines; }
int main(void) {
    daisy_steps s = {0};
    want("steady", run(720, 1080, .7, 60, 2000, 50, &s), 720);
    want("too busy", run(720, 1080, .95, 40, 2000, 1, &s), 660);
    s = (daisy_steps){0};
    want("busy for long stops at the smallest", run(720, 1080, .95, 20, 2000, 40, &s), 480);
    s = (daisy_steps){0};
    want("no memory left", run(720, 1080, .3, 60, 100, 1, &s), 660);
    s = (daisy_steps){0};
    want("little memory left", run(720, 1080, .3, 60, 400, 50, &s), 720);
    want("calm, but not for long", run(720, 1080, .3, 60, 2000, 2, &s), 720);
    want("calm", run(720, 1080, .3, 60, 2000, 1, &s), 810);
    want("the screen's own size is the most", run(720, 750, .3, 60, 2000, 50, &(daisy_steps){0}), 720);
    // a step up that is too much is taken back, and tried less and less often
    s = (daisy_steps){0};
    int lines = 720, changes = 0;
    for (int i = 0; i < 720; i++) { int next = daisy_next_lines(lines, 1080, lines > 720 ? .95 : .5, 60, 2000, &s); changes += next != lines; lines = next; }   // an hour
    if (changes > 40) { fprintf(stderr, "%d changes in an hour\n", changes); return 1; }
    return 0;
}
