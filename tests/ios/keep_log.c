/* w64/keep_log.h: the order in which a C library moves stdout and stderr to a file, and a crash message after it. */
#include "../../w64/keep_log.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
static int Close(int fd) { return keeplog_close(fd) ? 1 : !close(fd); }
static int Open(const char *p, int fl) { int d = open(p, fl, 0600); keeplog_open(d, (fl & O_ACCMODE) != O_RDONLY); return d; }
static int Dup(int fd) { int d = dup(fd); keeplog_dup(fd, d); return d; }
static void Write(int fd, const char *s) { write(fd, s, strlen(s)); keeplog_write(fd, s, strlen(s)); }
static int has(const char *p, const char *s) { char b[999] = {0}; int d = open(p, O_RDONLY); read(d, b, sizeof b - 1); close(d); return strstr(b, s) != 0; }
int main(int c, char **v) {
    char app[999], own[999], other[999]; snprintf(app, 999, "%s/app.log", v[1]); snprintf(own, 999, "%s/player.log", v[1]); snprintf(other, 999, "%s/save", v[1]);
    int d = open(app, O_RDWR | O_CREAT | O_APPEND, 0600); dup2(d, 2); close(d);
    int before = Open(other, O_WRONLY | O_CREAT); Write(before, "save data\n");
    Close(1); int in = Open(app, O_RDONLY); int f = Open(own, O_WRONLY | O_CREAT);     /* freopen(path, "w", stdout) */
    Close(2); int g = Dup(f);                                                          /* _dup2(1, 2) */
    int after = Open(other, O_WRONLY | O_APPEND);
    Write(f, "engine output\n"); Write(g, "engine error\n"); Write(after, "more save data\n"); write(2, "crash report\n", 13);
    assert(has(app, "engine output") && has(app, "engine error") && has(app, "crash report") && !has(app, "save data"));
    assert(has(own, "engine output") && has(own, "engine error") && !has(own, "crash report") && has(other, "more save data"));
    Close(f); int n = Open(other, O_WRONLY | O_APPEND); Write(n, "last save\n"); assert(!has(app, "last save"));   /* the number is used again */
    /* Unity's order: the log is open already, the two are saved, closed and replaced with copies, and it writes to the log itself */
    char late[999]; snprintf(late, 999, "%s/late.log", v[1]); int u = Open(late, O_WRONLY | O_CREAT);
    Dup(1); Dup(2); Close(1); Dup(u); Close(2); Dup(u); int s2 = Open(other, O_WRONLY | O_APPEND);
    Write(u, "late engine output\n"); Write(s2, "a new save\n");
    assert(has(app, "late engine output") && has(late, "late engine output") && !has(app, "a new save"));
    (void)in; puts("keep_log: passed"); return 0;
}
