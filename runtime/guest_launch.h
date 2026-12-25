/* One program starting another (k32_core.c, process.inc). A launcher's CreateProcess is noted here, and the app starts the
   program it named once the launcher has ended (ios/GuestLauncher.m, ios/AppHost.m). One program runs at a time. */
#pragma once
#include <stdint.h>
typedef struct {
    char *exe;          /* its Windows path, C:\data\bin\game.exe */
    char *cmdline;      /* as the launcher gave it */
    char *cwd;
    char *env;          /* NAME=value strings, an empty one last */
    uint32_t launcher_pid;
} pe2_handoff;          /* UTF-8 */
extern const char *pe2_can_start;       /* the Windows path of the one other translated program, or NULL: nothing can be started */
extern uint32_t pe2_pid_add;            /* a launcher's process ID differs from the game's, whose own is the app's */
int pe2_handoff_ready(pe2_handoff *out);   /* 1 when a program is to start next. out, if given, gets the strings to keep */
double pe2_handoff_age(void);           /* seconds since the launcher asked for it, or -1 */
void pe2_set_command(const char *line, int argc, char **argv);     /* the launcher's command line as given, then the build's own options */
void pe2_set_environment(const char *block);
void pe2_set_launcher_pid(uint32_t pid);
uint32_t pe2_launcher_pid(void);
/* Stops the program: no thread of it runs its code again. Each stops at a loop, a call or on its way back from a Windows
   function, where it holds none of the system's locks. Returns how many had not stopped in time. */
int pe2_end_program(double seconds);
extern volatile int pe2_over;           /* it has been stopped */
int pe2_halt(void);                     /* where a Windows function calls the program: does not return once it has (tstate.h) */
void pe2_drop_window(void);             /* gives the ended program's memory back; its addresses stay taken, and read as zero */
/* One window for both programs, where the device has no room for a second (glue.c, iOS). The app lends the launcher the
   game's before the game has used it, and empties it once nothing of the launcher can write there any more. */
void pe2_lend_window(uint8_t *base, uint64_t from, uint64_t size);     /* from: behind the alias of the app's image; size: what is reserved */
uint64_t pe2_window_alias_end(void);
uint64_t pe2_window_bytes(void);
extern int pe2_window_borrowed;
int pe2_reset_window(char *err, size_t errcap);
int pe2_quiet_program(double seconds);  /* after pe2_end_program: threads still in a Windows function are stopped there for good.
                                           Returns how many could not be */
