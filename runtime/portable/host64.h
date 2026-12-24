/* What the 64-bit runtime (w64/) expects of a Mac beyond host.h, for Android: included before every one of its files
   (tools/build_android.py). The parts with a body of their own are in runtime/android/host64.c. */
#pragma once
#include "host.h"
#define DAISY_HOST64 1
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <malloc.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>

/* ---- memory. Android marks the pointers its heap gives out in their top byte; the manifest turns that off, as programs compare theirs */
static inline size_t malloc_size(const void *p) { return malloc_usable_size((void *)p); }
#ifndef MADV_FREE
#define MADV_FREE 8
#endif
typedef struct { uint64_t start, end; int prot, max; } host_region;
int host_region_at(uint64_t a, host_region *r);                 /* the first one that ends above a; 0: none */
int host_read(uint64_t from, void *to, size_t n, size_t *got);  /* of this process; no fault when it is not there */
#define VM_FLAGS_FIXED 0
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
static inline kern_return_t vm_allocate(task_t t, vm_address_t *a, vm_size_t n, int f) {
    (void)t; (void)f; void *p = mmap((void *)*a, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == (void *)*a) return KERN_SUCCESS;
    if (p != MAP_FAILED) munmap(p, n);
    return 3;
}
static inline kern_return_t vm_deallocate(task_t t, vm_address_t a, vm_size_t n) { (void)t; return munmap((void *)a, n) ? 4 : 0; }
static inline kern_return_t vm_read_overwrite(task_t t, vm_address_t a, vm_size_t n, vm_address_t to, vm_size_t *got) { (void)t; size_t k = 0; int r = host_read(a, (void *)to, n, &k); if (got) *got = k; return r ? 1 : 0; }
typedef struct { int protection, max_protection; } vm_region_basic_info_data_64_t; typedef void *vm_region_info_t;
#define VM_REGION_BASIC_INFO_COUNT_64 1
#define VM_REGION_BASIC_INFO_64 9
static inline kern_return_t vm_region_64(task_t t, vm_address_t *a, vm_size_t *n, int f, vm_region_info_t i, mach_msg_type_number_t *c, mach_port_t *o) {
    (void)t; (void)f; (void)c; (void)o; host_region r; if (!host_region_at(*a, &r)) return 1;
    *a = r.start; *n = r.end - r.start; ((vm_region_basic_info_data_64_t *)i)->protection = r.prot; ((vm_region_basic_info_data_64_t *)i)->max_protection = r.max; return 0;
}
typedef struct { uint64_t phys_footprint, resident_size; } task_vm_info_data_t; typedef void *task_info_t;
struct mach_task_basic_info { uint64_t resident_size, resident_size_max, virtual_size; };
#define TASK_VM_INFO 22
#define TASK_VM_INFO_COUNT 1
#define MACH_TASK_BASIC_INFO 20
#define MACH_TASK_BASIC_INFO_COUNT 1
uint64_t host_resident(void), host_available(void);
static inline kern_return_t task_info(task_t t, int what, task_info_t i, mach_msg_type_number_t *n) {
    (void)t; (void)n; uint64_t r = host_resident();
    if (what == TASK_VM_INFO) { ((task_vm_info_data_t *)i)->phys_footprint = ((task_vm_info_data_t *)i)->resident_size = r; }
    else { struct mach_task_basic_info *b = i; b->resident_size = b->resident_size_max = b->virtual_size = r; }
    return 0;
}
static inline uint64_t os_proc_available_memory(void) { return host_available(); }

/* ---- threads. A garbage collector stops the program's threads and reads their registers: here with a signal, in whose
   handler the thread waits until it is let go. */
static inline int pthread_threadid_np(pthread_t t, uint64_t *id) { *id = t ? (uint64_t)pthread_gettid_np(t) : (uint64_t)gettid(); return 0; }
static inline int pthread_cpu_number_np(size_t *n) { int c = sched_getcpu(); *n = c < 0 ? 0 : (size_t)c; return 0; }
static inline int pthread_cond_timedwait_relative_np(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *d) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); t.tv_sec += d->tv_sec; t.tv_nsec += d->tv_nsec;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    return pthread_cond_timedwait_monotonic_np(c, m, &t);
}
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP
typedef struct { uint64_t __x[29], __fp, __lr, __sp, __pc; } arm_thread_state64_t; typedef void *thread_state_t;
#define ARM_THREAD_STATE64 6
#define ARM_THREAD_STATE64_COUNT 1
#define arm_thread_state64_get_sp(t) ((t).__sp)
kern_return_t thread_suspend(thread_t t), thread_resume(thread_t t), thread_get_state(thread_t t, int what, thread_state_t s, mach_msg_type_number_t *n);
typedef struct { uint32_t cpu_ticks[4]; } host_cpu_load_info_data_t; typedef void *host_info_t;
#define HOST_CPU_LOAD_INFO 3
#define HOST_CPU_LOAD_INFO_COUNT 1
static inline mach_port_t mach_host_self(void) { return 1; }
static inline kern_return_t host_statistics(mach_port_t h, int w, host_info_t i, mach_msg_type_number_t *n) { (void)h; (void)w; (void)i; (void)n; return 5; }
static inline const char *mach_error_string(int e) { (void)e; return "in use"; }

/* ---- the kernel's answers by name */
#define sysctlbyname host_sysctl
int host_sysctl(const char *n, void *o, size_t *l, void *w, size_t k);

/* ---- files */
#define F_GETPATH 0x7001
static inline int host_fcntl(int fd, int c, ...) {
    va_list a; va_start(a, c); void *p = va_arg(a, void *); va_end(a);
    if (c != F_GETPATH) return fcntl(fd, c, p);
    char l[40]; snprintf(l, sizeof l, "/proc/self/fd/%d", fd); ssize_t n = readlink(l, p, 1023); if (n < 0) return -1; ((char *)p)[n] = 0; return 0;
}
#define fcntl host_fcntl
#define RENAME_EXCL 1
#define F_FULLFSYNC 0x7002
int renamex_np(const char *a, const char *b, unsigned f);
#define COPYFILE_ALL 15
#define COPYFILE_DATA 8
int host_copyfile(const char *a, const char *b);
#define copyfile(a, b, s, f) host_copyfile(a, b)
#define st_birthtime st_ctime
#define LC_C_LOCALE ((locale_t)0)
#define d_namlen d_reclen

static inline size_t host_tmpdir(char *d, size_t n) { const char *t = getenv("TMPDIR"); if (!t) return 0; return (size_t)snprintf(d, n, "%s/", t); }
#include <sys/socket.h>
static inline int getpeereid(int fd, uid_t *u, gid_t *g) { struct ucred c; socklen_t n = sizeof c; if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &n)) return -1; *u = c.uid; *g = c.gid; return 0; }

/* ---- small things of its C library */
void host_qsort_b(void *b, size_t n, size_t w, int (^f)(const void *, const void *));
#define qsort_b host_qsort_b
