// Stands in for the PE32 runtime (k32_core.c, arm64/spin.h), whose presence adds the switches to the settings sheet.
int rest_state = -1;
int spin_state = -1;
int pe2_spin_rest(int on) { spin_state = on; return 1; }
int pe2_clock_rest(int on) { rest_state = on; return 1; }

// And for either runtime's input: what the on-screen keyboard and a tap passed on by the pad send the game.
char typed_keys[512];
int passed_taps;
#include <stdio.h>
#include <string.h>
void daisy_key(int vk, int down, int ch) {
    size_t n = strlen(typed_keys);
    if (vk) n += snprintf(typed_keys+n, sizeof typed_keys-n, "%c%x ", down ? '+' : '-', vk);
    if (ch) snprintf(typed_keys+n, sizeof typed_keys-n, "'%x ", ch);
}
int right_taps, game_finger, seconds;
double scrolled;
typedef struct { double x, y; } Point;
int daisy_tap(void *window, Point p, int right) { (void)window; (void)p; right_taps += right; return ++passed_taps; }
int daisy_second(int on) { if (!on) { seconds--; return 0; } seconds += game_finger; return game_finger; }
int daisy_scroll(void *window, Point p, double by) { (void)window; (void)p; scrolled += by; return 1; }
const char *built_options;                      /* what the app was built with (ios/LaunchOptions.h) */
const char *daisy_built_options(void) { return built_options; }
