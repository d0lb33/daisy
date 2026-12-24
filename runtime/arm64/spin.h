/* Rests for a thread that waits for another one in a loop. A loop that only reads memory and keeps nothing from one
   round to the next can end only when some other thread writes what it reads, so its thread may pause between two
   looks (lift_a64.py waits() finds such loops and counts their rounds in c->spin). On a phone the core it held at full
   speed for nothing is then free for the thread it waits for, and heats the others less.

   A round soon after the loop began goes on at once. Then the core waits in place for a microsecond at a time, which
   a write is seen through as fast as before. Only a wait that has lasted SPIN_LONG gives the core up, for SPIN_REST
   at a time. A system that wakes the thread late three times running gets no rests for two seconds. */
#include <mach/mach_time.h>
#ifdef __wasm__
#define SPIN_PAUSE() (void)0
#else
#define SPIN_PAUSE() __asm__ volatile("wfe")
#endif
enum { SPIN_ROUNDS = 200, SPIN_LONG = 60000, SPIN_REST = 100000, SPIN_LATE = 1000000 };   /* rounds, then ns */
static _Atomic int g_spin_rest = -1; static _Atomic uint64_t g_spin_ns, g_spin_late; static _Atomic uint32_t g_spin_rests;
int pe2_spin_rest(int on) { g_spin_rest = on; return 1; }
int pe2_spin_resting(void) { return g_spin_rest != 0; }
/* of all threads: seconds in waiting loops, rests, and how late the rests ended in total */
void pe2_spin_times(double t[3]) { t[0] = g_spin_ns / 1e9; t[1] = g_spin_rests; t[2] = g_spin_late / 1e9; }
void a64_spin(cpu_t *c) {
    static __thread uint64_t began, last, none_before; static __thread uint32_t strikes;
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
#define SPIN_NS() (mach_absolute_time() * tb.numer / tb.denom)
    uint64_t now = SPIN_NS();
    if (c->spin == SPIN_ROUNDS + 1) { began = last = now; return; }
    if (c->spin > 1u << 30) c->spin = SPIN_ROUNDS + 2;
    g_spin_ns += now - last; last = now;
    if (g_spin_rest < 0) { const char *e = getenv("PE2_SPIN_REST"); g_spin_rest = e ? atoi(e) != 0 : TARGET_OS_IPHONE; }
    if (!g_spin_rest || now < none_before) return;
    if (now - began < SPIN_LONG) { SPIN_PAUSE(); return; }
    mach_wait_until(mach_absolute_time() + (uint64_t)SPIN_REST * tb.denom / tb.numer);
    uint64_t up = SPIN_NS(), late = up - now > SPIN_REST ? up - now - SPIN_REST : 0;
    g_spin_ns += up - now; last = up; g_spin_rests++; g_spin_late += late;
    if (late < SPIN_LATE) strikes = 0; else if (++strikes == 3) { strikes = 0; none_before = up + 2000000000ull; }
}
