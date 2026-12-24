// Stands in for the PE32 runtime (k32_core.c, arm64/spin.h), whose presence adds the switches to the settings sheet.
int rest_state = -1;
int spin_state = -1;
int pe2_spin_rest(int on) { spin_state = on; return 1; }
int pe2_clock_rest(int on) { rest_state = on; return 1; }
