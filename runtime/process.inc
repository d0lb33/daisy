/* Starting another program. Included by k32_core.c, for its handles, waits and environment.

   There is one Windows process at a time. CreateProcess for the program the app was built to run next (pe2_can_start)
   returns handles as Windows does, and the app runs that program after this one ends. Until then it has not started, so
   nothing can be exchanged with it: a wait for it fails at once, and its memory cannot be reached. */
#include <sys/stat.h>
#include "guest_launch.h"
const char *pe2_can_start; uint32_t pe2_pid_add;
static char child_process;                                  /* what an H_PROCESS handle of the other program holds; NULL is this one */
static char launcher_process;
static uint32_t g_launcher_pid, g_launcher_exit;
static int g_launcher_alive;
static struct { int made, suspended_said, cancelled, waited, polls; double at; wobj *thread; pe2_handoff h; } g_child;
static uint32_t own_pid(void) { return (uint32_t)getpid() + pe2_pid_add; }

void pe2_set_launcher_pid(uint32_t pid) { g_launcher_pid = pid; g_launcher_alive = pid != 0; g_launcher_exit = 0; }
uint32_t pe2_launcher_pid(void) { return g_launcher_alive ? g_launcher_pid : 0; }
static int is_launcher(uint32_t h) { return h_type(h) == H_PROCESS && h_get(h, H_PROCESS) == &launcher_process; }

static int is_child(uint32_t h) {
    int t = h_type(h);
    return g_child.made && ((t == H_PROCESS && h_get(h, H_PROCESS) == &child_process) || (t == H_THREAD && h_get(h, H_THREAD) == g_child.thread));
}
int pe2_child_wait(uint32_t n, const uint32_t *hs, uint32_t ms) {      /* 1 when the wait is for the other program, and cannot end */
    if (!g_child.made || !ms) return 0;
    for (uint32_t i = 0; i < n; i++) if (is_child(hs[i])) {
        if (!g_child.waited++) fprintf(stderr, "pe2: unsupported: this program waits for %s, which starts only when this one has ended. The wait fails at once\n", g_child.h.exe);
        set_last_error(50); return 1;                       /* ERROR_NOT_SUPPORTED */
    }
    return 0;
}
static int child_refused(uint32_t process, const char *what) {
    if (is_launcher(process)) {
        fprintf(stderr, "pe2: unsupported: %s on the program that started this one. Refused\n", what);
        set_last_error(5); return 1;
    }
    if (!is_child(process)) return 0;
    fprintf(stderr, "pe2: unsupported: %s on %s, which has not started. Refused\n", what, g_child.h.exe);
    set_last_error(5); return 1;                            /* ERROR_ACCESS_DENIED */
}

static int is_file(const char *win) { char *h = win2host(win); struct stat st; int r = !stat(h, &st) && S_ISREG(st.st_mode); free(h); return r; }
void pe2_full_path(const char *in, char *out, size_t cap);  /* k32_files.c */
extern const char *pe2_cwd(void);
/* the file a name leads to, as CreateProcess looks for it: beside the program, then in the current folder */
static char *program_file(const char *name, int add_exe) {
    char tmp[1100], full[1100]; const char *base = name;
    for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') base = p + 1;
    snprintf(tmp, sizeof tmp, "%s%s", name, add_exe && !strchr(base, '.') ? ".exe" : "");
    if (base == name) {
        snprintf(full, sizeof full, "%s\\%s", pe2_gamedir_win, pe2_module_rel(pe2_program_exe));
        char *s = strrchr(full, '\\'); snprintf(s + 1, sizeof full - (s + 1 - full), "%s", tmp);
        if (is_file(full)) return strdup(full);
    }
    pe2_full_path(tmp, full, sizeof full);
    return is_file(full) ? strdup(full) : NULL;
}
static char *program_named(const char *app, const char *line) {
    if (app) return program_file(app, 0);
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '"') {
        const char *e = strchr(line + 1, '"'); size_t n = e ? (size_t)(e - line - 1) : strlen(line + 1);
        char *t = strndup(line + 1, n), *r = program_file(t, 1); free(t); return r;
    }
    /* C:\Program Files\a b.exe -x, without quotes: Windows tries it up to each space in turn */
    for (size_t i = 1; *line; i++) if (!line[i - 1] || line[i - 1] == ' ' || line[i - 1] == '\t') {
        char *t = strndup(line, i - 1), *r = *t ? program_file(t, 1) : NULL; free(t);
        if (r || !line[i - 1]) return r;
    }
    return NULL;
}
static char *env_joined(void) {
    size_t n = 1; for (int i = 0; g_env[i]; i++) n += strlen(g_env[i]) + 1;
    char *b = malloc(n), *p = b; for (int i = 0; g_env[i]; i++) p = stpcpy(p, g_env[i]) + 1;
    *p = 0; return b;
}
static char *env_given(uint32_t block, int wide) {
    size_t cap = 4096, n = 0; char *b = malloc(cap); const uint16_t *w = P(block); const char *s = P(block);
    for (;;) {
        char *one = wide ? w2u(w) : strdup(s); size_t l = strlen(one) + 1;
        if (n + l + 1 > cap) b = realloc(b, cap = (n + l) * 2);
        memcpy(b + n, one, l); free(one);
        if (l == 1) return b;                               /* the empty string that ends the block */
        n += l; if (wide) w += wlen(w) + 1; else s += l;
    }
}
void pe2_set_environment(const char *block) {
    int n = 0;
    for (const char *p = block; *p && n < (int)(sizeof g_env / sizeof *g_env) - 1; p += strlen(p) + 1) g_env[n++] = strdup(p);
    g_env[n] = 0;
}
void pe2_set_command(const char *line, int argc, char **argv) { command_line(line, argc, argv); }

/* 0 when it will be started; else the error. */
static uint32_t child_start(const char *app, const char *line, const char *dir, char *env, uint32_t flags) {
    const char *said = app ? app : line;
    char *exe = program_named(app, line), full[1100]; uint32_t e = 0;
    if (!exe) { fprintf(stderr, "pe2: cannot start \"%s\": there is no such program in the game's folder\n", said); e = 2; }
    else if (!pe2_can_start || strcasecmp(exe, pe2_can_start)) {
        fprintf(stderr, "pe2: cannot start %s: it is not a program this app was built with%s%s\n", exe, pe2_can_start ? ", which is " : "", pe2_can_start ? pe2_can_start : ""); e = 2; }
    else if (g_child.made && !g_child.cancelled) { fprintf(stderr, "pe2: unsupported: %s is to start already, and only one program can\n", g_child.h.exe); e = 50; }
    if (!e && dir) {
        pe2_full_path(dir, full, sizeof full);
        char *h = win2host(full); struct stat st; if (stat(h, &st) || !S_ISDIR(st.st_mode)) e = 267; free(h);   /* ERROR_DIRECTORY */
        if (e) fprintf(stderr, "pe2: cannot start %s in %s: there is no such folder\n", exe, full);
    }
    if (e) { free(exe); free(env); set_last_error(e); return e; }
    pthread_mutex_lock(&g_wl);
    wobj *t = calloc(1, sizeof *t); t->exitcode = 259; t->suspended = (flags & 4) != 0;      /* CREATE_SUSPENDED */
    g_child.made = 1; g_child.cancelled = g_child.waited = g_child.polls = 0; g_child.thread = t; g_child.at = secs();
    g_child.h = (pe2_handoff){.exe = exe, .cmdline = strdup(line ? line : app), .cwd = strdup(dir ? full : pe2_cwd()), .env = env ? env : env_joined()};
    pthread_mutex_unlock(&g_wl);
    fprintf(stderr, "pe2: %s starts when this program ends: %s (in %s)\n", exe, g_child.h.cmdline, g_child.h.cwd);
    return 0;
}
static uint64_t create_process(uint32_t *a, int wide) {
    if (!a[0] && !a[1]) { set_last_error(87); return 0; }
    char *app = a[0] ? wide ? w2u(P(a[0])) : strdup(P(a[0])) : NULL, *line = a[1] ? wide ? w2u(P(a[1])) : strdup(P(a[1])) : NULL;
    char *dir = a[7] ? wide ? w2u(P(a[7])) : strdup(P(a[7])) : NULL;
    uint32_t e = child_start(app, line, dir, a[6] ? env_given(a[6], (a[5] & 0x400) != 0) : NULL, a[5]);
    free(app); free(line); free(dir);
    if (e) return 0;
    if (a[8] && ((uint32_t *)P(a[8]))[11] & 0x100)          /* STARTF_USESTDHANDLES */
        fprintf(stderr, "pe2: unsupported: this program gives the one it starts its own input and output handles. They are not passed on\n");
    if (a[9]) { uint32_t *p = P(a[9]); p[0] = h_new(H_PROCESS, &child_process); p[1] = h_new(H_THREAD, g_child.thread); p[2] = (uint32_t)getpid(); p[3] = p[2] + 1; }
    set_last_error(0); return 1;
}
NATIVE(kernel32, CreateProcessA, 10) { return create_process(a, 0); }
NATIVE(kernel32, CreateProcessW, 10) { return create_process(a, 1); }

/* ShellExecute of a program: 1 when it will be started. file and args as UTF-8, or NULL */
int pe2_shell_start(const char *verb, const char *file, const char *args, const char *dir) {
    if (!file || (verb && *verb && strcasecmp(verb, "open") && strcasecmp(verb, "runas"))) return 0;
    if (strstr(file, "://")) return 0;
    size_t n = strlen(file) + (args ? strlen(args) : 0) + 4; char *line = malloc(n);
    snprintf(line, n, "\"%s\"%s%s", file, args && *args ? " " : "", args ? args : "");
    uint32_t e = child_start(NULL, line, dir && *dir ? dir : NULL, NULL, 0); free(line);
    return !e;
}
uint32_t pe2_child_handle(void) { return g_child.made ? h_new(H_PROCESS, &child_process) : 0; }

int pe2_handoff_ready(pe2_handoff *out) {
    if (!g_child.made || g_child.cancelled) return 0;
    if (g_child.thread->suspended) {
        if (!g_child.suspended_said++) fprintf(stderr, "pe2: %s was created suspended and never resumed, so it does not start\n", g_child.h.exe);
        return 0;
    }
    if (out) { *out = g_child.h; out->launcher_pid = g_child.waited ? own_pid() : 0; }
    return 1;
}
double pe2_handoff_age(void) { return g_child.made && !g_child.cancelled && !g_child.thread->suspended ? secs() - g_child.at : -1; }

/* the end of this process, or of the other one before it began */
static int child_ended(uint32_t h, uint32_t code) {
    if (is_launcher(h)) { g_launcher_alive = 0; g_launcher_exit = code; return 1; }
    if (!is_child(h)) return 0;
    g_child.cancelled = 1; fprintf(stderr, "pe2: this program ended %s before it started\n", g_child.h.exe); return 1;
}
/* OpenProcess returns a closeable handle, unlike GetCurrentProcess. No other
   process is visible inside the guest but one it is to start. */
NATIVE(kernel32, OpenProcess, 3) {
    int child = g_child.made && a[2] == (uint32_t)getpid() && a[2] != own_pid();
    int launcher = g_launcher_alive && a[2] == g_launcher_pid && a[2] != own_pid();
    if (a[2] != own_pid() && !child && !launcher) { set_last_error(a[2] ? 5 : 87); return 0; }
    uint32_t h = h_new(H_PROCESS, child ? &child_process : launcher ? &launcher_process : NULL);
    if (!h) set_last_error(8);
    return h;
}
NATIVE(kernel32, GetProcessId, 1) {
    if (a[0] != 0xffffffffu && h_type(a[0]) != H_PROCESS) { set_last_error(6); return 0; }
    if (a[0] != 0xffffffffu && is_child(a[0])) return (uint32_t)getpid();
    if (a[0] != 0xffffffffu && is_launcher(a[0])) return g_launcher_pid;
    return own_pid();
}
NATIVE(kernel32, GetExitCodeProcess, 2) {
    if (!n_kernel32_GetProcessId(a)) return 0;
    if (!a[1]) { set_last_error(87); return 0; }
    if (a[0] != 0xffffffffu && is_child(a[0]) && g_child.polls++ == 20)
        fprintf(stderr, "pe2: unsupported: this program keeps asking whether %s has ended, which starts only when this one has\n", g_child.h.exe);
    *(uint32_t *)P(a[1]) = a[0] != 0xffffffffu && is_launcher(a[0]) && !g_launcher_alive ? g_launcher_exit : 259; /* STILL_ACTIVE */
    return 1;
}
/* another program's memory; this one's own is reached as Windows allows */
static uint32_t memory_copy(uint32_t *a, int write) {
    if (child_refused(a[0], write ? "WriteProcessMemory" : "ReadProcessMemory")) return 0;
    if (a[0] != 0xffffffffu && h_type(a[0]) != H_PROCESS) { set_last_error(6); return 0; }
    memmove(P(write ? a[1] : a[2]), P(write ? a[2] : a[1]), a[3]);
    if (a[4]) *(uint32_t *)P(a[4]) = a[3];
    return 1;
}
NATIVE(kernel32, ReadProcessMemory, 5) { return memory_copy(a, 0); }
NATIVE(kernel32, WriteProcessMemory, 5) { return memory_copy(a, 1); }
NATIVE(kernel32, VirtualAllocEx, 5) { if (child_refused(a[0], "VirtualAllocEx")) return 0; return n_kernel32_VirtualAlloc(a + 1); }
NATIVE(kernel32, VirtualFreeEx, 4) { if (child_refused(a[0], "VirtualFreeEx")) return 0; return n_kernel32_VirtualFree(a + 1); }
NATIVE(kernel32, VirtualProtectEx, 5) { if (child_refused(a[0], "VirtualProtectEx")) return 0; return n_kernel32_VirtualProtect(a + 1); }
NATIVE(kernel32, CreateRemoteThread, 7) {
    if (child_refused(a[0], "CreateRemoteThread")) return 0;
    uint32_t b[6] = {a[1], a[2], a[3], a[4], a[5], a[6]}; return n_kernel32_CreateThread(b);
}

/* ---- the end of the program inside an app that goes on ---- */
int pe2_end_program(double seconds) {
    pe2_ts *self = t_ts; int left; double end = secs() + seconds;
    pthread_mutex_lock(&g_wl);
    pe2_over = 1;                                           /* a thread that begins now finds it (tstate.h, ts_adopt) */
    for (pe2_ts *t = g_ts_all; t; t = t->next) if (t != self) __atomic_store_n(&t->poll, 1, __ATOMIC_SEQ_CST);
    wake_all(); pthread_mutex_unlock(&g_wl);
    for (;;) {
        left = 0;
        pthread_mutex_lock(&g_wl); for (pe2_ts *t = g_ts_all; t; t = t->next) left += t != self && !t->exited && atomic_load(&t->guest); pthread_mutex_unlock(&g_wl);
        if (!left || secs() > end) return left;
        usleep(1000);
    }
}

/* The next program gets this one's memory, so a thread that is in a Windows function must not come back and write its result
   there. One that parks is done. One that has only waited in the kernel, for longer than a picture or a file takes, is
   suspended for good: by then it holds none of the system's locks. */
int pe2_quiet_program(double seconds) {
    enum { MAX = 256 }; static struct { pe2_ts *ts; double since; uint64_t ran; int stopped; } seen[MAX];
    pe2_ts *self = t_ts; double end = secs() + seconds; int left;
    memset(seen, 0, sizeof seen);
    for (;;) {
        double now = secs(); left = 0;
        pthread_mutex_lock(&g_wl);
        for (pe2_ts *t = g_ts_all; t; t = t->next) {
            if (t == self || t->exited || !t->port || atomic_load(&t->parked)) continue;
            int i = 0; while (i < MAX && seen[i].ts && seen[i].ts != t) i++;
            if (i == MAX) { left++; continue; }
            if (seen[i].stopped) continue;
            thread_basic_info_data_t b; mach_msg_type_number_t c = THREAD_BASIC_INFO_COUNT;
            if (thread_info(t->port, THREAD_BASIC_INFO, (thread_info_t)&b, &c)) { left++; continue; }
            uint64_t ran = 1000000ull * (uint64_t)(b.user_time.seconds + b.system_time.seconds) + (uint64_t)(b.user_time.microseconds + b.system_time.microseconds);
            if (!seen[i].ts || seen[i].ran != ran || b.run_state != TH_STATE_WAITING || atomic_load(&t->guest)) {
                seen[i].ts = t; seen[i].ran = ran; seen[i].since = now;
            } else if (now - seen[i].since > 1.1 && thread_suspend(t->port) == KERN_SUCCESS) { seen[i].stopped = 1; continue; }
            left++;
        }
        pthread_mutex_unlock(&g_wl);
        if (!left || now > end) return left;
        usleep(10000);
    }
}
