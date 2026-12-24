/* iOS: a program's C library sends stdout and stderr to a file by closing their handles and opening the file in their
   place (Unity's Player.log). Followed to the letter that closes the app's own log, the one a player can share, and the
   rest of the run, crash reports included, goes to a file deep in the app's data. So 0 to 2 stay open, and what is
   written to a file opened in place of 1 or 2 also goes to the app's log. */
#pragma once
#include <stdint.h>
#include <unistd.h>
static _Atomic uint8_t g_logfd[1024];      /* files that stand for stdout or stderr */
static __thread int t_stdgone;             /* this thread just closed one of the two */
/* 1: leave it open */
static int keeplog_close(int fd) {
    if (fd >= 0 && fd <= 2) { if (fd) t_stdgone = 1; return 1; }
    if (fd > 2 && fd < 1024) g_logfd[fd] = 0;
    return 0;
}
static void keeplog_open(int fd, int writes) { if (writes && t_stdgone && fd > 2 && fd < 1024) g_logfd[fd] = 1; if (writes) t_stdgone = 0; }
/* A copy of a file made where one of the two just was stands for it, and so does the file (Unity opens its log first,
   then closes each of the two and copies the log's handle into its place). */
static void keeplog_dup(int from, int to) {
    if (from <= 2 || from >= 1024 || to <= 2 || to >= 1024) return;
    if (t_stdgone) g_logfd[from] = 1;
    if (g_logfd[from]) { g_logfd[to] = 1; t_stdgone = 0; }
}
static void keeplog_write(int fd, const void *b, size_t n) { if (fd > 2 && fd < 1024 && g_logfd[fd]) write(2, b, n); }
