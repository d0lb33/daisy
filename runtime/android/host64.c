/* Android under the 64-bit runtime: what runtime/portable/host64.h declares. */
#include <dirent.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/uio.h>

/* ---- blocks: only ones that are passed down and never kept */
void *_NSConcreteStackBlock[32], *_NSConcreteGlobalBlock[32];
static _Thread_local int (^t_cmp)(const void *, const void *);
static int cmp(const void *a, const void *b) { return t_cmp(a, b); }
void host_qsort_b(void *b, size_t n, size_t w, int (^f)(const void *, const void *)) { int (^was)(const void *, const void *) = t_cmp; t_cmp = f; qsort(b, n, w, cmp); t_cmp = was; }

/* ---- memory */
int host_read(uint64_t from, void *to, size_t n, size_t *got) {
    struct iovec l = {to, n}, r = {(void *)from, n}; ssize_t k = process_vm_readv(getpid(), &l, 1, &r, 1, 0); *got = k > 0 ? (size_t)k : 0; return k == (ssize_t)n ? 0 : -1;
}
/* A collector asks about each stopped thread's stack, and every thread but its own is stopped then: no lock another may hold (stdio, malloc) is taken. */
int host_region_at(uint64_t a, host_region *out) {
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC); if (fd < 0) return 0;
    char b[4096]; uint64_t v[2] = {0}; int f = 0, prot = 0, ok = 0; ssize_t k; host_region m = {0};
    /* start-end rwxp ... */
    while ((k = read(fd, b, sizeof b)) > 0) for (ssize_t i = 0; i < k; i++) {
        char c = b[i];
        if (c == '\n') {
            if (ok && (v[0] != m.end || prot != m.prot)) goto done;
            if (ok) m.end = v[1]; else if (v[1] > a) { m = (host_region){v[0], v[1], prot, 7}; ok = 1; }
            v[0] = v[1] = 0; f = prot = 0; continue;
        }
        if (f < 2) { if (c == '-' || c == ' ') f++; else v[f] = v[f] << 4 | (uint64_t)(c <= '9' ? c - '0' : c - 'a' + 10); }
        else if (f == 2) { if (c == 'r') prot |= 1; else if (c == 'w') prot |= 2; else if (c == 'x') prot |= 4; else if (c == ' ') f++; }
    }
done:
    close(fd); if (ok) *out = m; return ok;
}
static uint64_t read_kb(const char *file, const char *key) {
    FILE *f = fopen(file, "r"); char l[200]; unsigned long long v = 0; if (!f) return 0;
    size_t n = strlen(key); while (fgets(l, sizeof l, f)) if (!strncmp(l, key, n)) { sscanf(l + n, " %llu", &v); break; }
    fclose(f); return v << 10;
}
uint64_t host_resident(void) { return read_kb("/proc/self/status", "VmRSS:"); }
uint64_t host_available(void) { return read_kb("/proc/meminfo", "MemAvailable:"); }
int host_sysctl(const char *n, void *o, size_t *l, void *w, size_t k) {
    (void)w; (void)k; uint64_t v;
    if (!strcmp(n, "hw.logicalcpu") || !strcmp(n, "hw.physicalcpu") || !strcmp(n, "hw.ncpu")) v = (uint64_t)sysconf(_SC_NPROCESSORS_CONF);
    else if (!strcmp(n, "hw.memsize")) v = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE);
    else if (!strcmp(n, "hw.cachelinesize")) v = 64;
    else return -1;
    memcpy(o, &v, *l < 8 ? *l : 8); return 0;
}

/* ---- files */
int renamex_np(const char *a, const char *b, unsigned f) {
    if (f & RENAME_EXCL && !access(b, F_OK)) { errno = EEXIST; return -1; }        /* the shared storage cannot do it in one step */
    return rename(a, b);
}
int host_copyfile(const char *a, const char *b) {
    int i = open(a, O_RDONLY | O_CLOEXEC), o = i < 0 ? -1 : open(b, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644), r = -1; char *t = malloc(1 << 20); ssize_t n;
    if (o >= 0 && t) { r = 0; while ((n = read(i, t, 1 << 20)) > 0) if (write(o, t, (size_t)n) != n) { r = -1; break; } if (n < 0) r = -1; }
    free(t); if (i >= 0) close(i); if (o >= 0) close(o); return r;
}

/* ---- stopping a thread: it says where it was and waits in the handler. Nothing here takes a lock, as the thread may hold any. */
#define STOP_SIGNAL (SIGRTMAX - 3)
static struct stopped { _Atomic int tid, count; arm_thread_state64_t at; sem_t here; _Atomic int in; } g_stop[256];
static pthread_mutex_t g_stopm = PTHREAD_MUTEX_INITIALIZER;
static struct stopped *stop_of(int tid, int make) {
    for (int i = 0; i < 256; i++) if (g_stop[i].tid == tid) return &g_stop[i];
    if (make) for (int i = 0; i < 256; i++) if (!g_stop[i].tid) { g_stop[i].tid = tid; return &g_stop[i]; }
    if (make) for (int i = 0; i < 256; i++) if (!g_stop[i].count && !g_stop[i].in) { g_stop[i].tid = tid; return &g_stop[i]; }   /* threads end */
    return 0;
}
static void on_stop_signal(int s, siginfo_t *si, void *uc_) {
    (void)s; (void)si; int e = errno; struct stopped *t = stop_of(gettid(), 0); if (!t) return;
    const mcontext_t *m = &((ucontext_t *)uc_)->uc_mcontext;
    memcpy(t->at.__x, m->regs, sizeof t->at.__x); t->at.__fp = m->regs[29]; t->at.__lr = m->regs[30]; t->at.__sp = m->sp; t->at.__pc = m->pc;
    t->in = 1; sem_post(&t->here);
    for (int c; (c = t->count) > 0; ) syscall(SYS_futex, &t->count, FUTEX_WAIT_PRIVATE, c, 0, 0, 0);
    t->in = 0; errno = e;
}
kern_return_t thread_suspend(thread_t tid) {
    pthread_mutex_lock(&g_stopm);
    static int on; if (!on) { on = 1; for (int i = 0; i < 256; i++) sem_init(&g_stop[i].here, 0, 0); struct sigaction a = {0}; a.sa_sigaction = on_stop_signal; a.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK; sigfillset(&a.sa_mask); sigaction(STOP_SIGNAL, &a, 0); }
    struct stopped *t = stop_of((int)tid, 1); int r = 5;
    if (t && t->count > 0) { t->count++; r = 0; }
    else if (t) {
        while (t->in) sched_yield();                                 /* still on its way out of the last stop: it must see the 0 */
        t->count = 1;
        if (syscall(SYS_tgkill, getpid(), (int)tid, STOP_SIGNAL)) { t->count = 0; t->tid = 0; }
        else { while (sem_wait(&t->here) && errno == EINTR) { } r = 0; }
    }
    pthread_mutex_unlock(&g_stopm); return r;
}
kern_return_t thread_resume(thread_t tid) {
    pthread_mutex_lock(&g_stopm); struct stopped *t = stop_of((int)tid, 0); int r = 5;
    if (t && t->count > 0) { r = 0; if (--t->count == 0) syscall(SYS_futex, &t->count, FUTEX_WAKE_PRIVATE, INT_MAX, 0, 0, 0); }
    pthread_mutex_unlock(&g_stopm); return r;
}
kern_return_t thread_get_state(thread_t tid, int what, thread_state_t s, mach_msg_type_number_t *n) {
    (void)what; (void)n; struct stopped *t = stop_of((int)tid, 0); if (!t || !t->in) return 5;
    memcpy(s, &t->at, sizeof t->at); return 0;
}
