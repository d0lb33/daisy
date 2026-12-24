/* What the runtime's C files expect of a Mac, for a browser and for Android: included before every one of them
   (tools/build_web.py, tools/build_android.py). Only what they call is here. The headers in include/ are empty but for their names, and lead here. */
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#define DAISY_NOT_MAC 1
#include <stdint.h>
#include <stddef.h>
#define greg_t sys_greg_t                     /* the program's registers have this name (runtime/arm64/x86cpu.h) */
#include <pthread.h>
#include <signal.h>
#include <ucontext.h>
#undef greg_t
#include <errno.h>
#include <time.h>
#include <unistd.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/threading.h>
#else
#include <stdlib.h>
#include <sys/mman.h>
#endif

/* ---- time: one nanosecond is one tick */
typedef struct { uint32_t numer, denom; } mach_timebase_info_data_t;
static inline int mach_timebase_info(mach_timebase_info_data_t *t) { t->numer = t->denom = 1; return 0; }
static inline uint64_t mach_absolute_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
static inline uint64_t clock_gettime_nsec_np(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
#ifdef __EMSCRIPTEN__
void host_rest(uint64_t ns);                     /* runtime/wasm/web_host.c */
static inline int mach_wait_until(uint64_t t) { uint64_t n = mach_absolute_time(); if (t > n) host_rest(t - n); return 0; }
#else
static inline int mach_wait_until(uint64_t t) { struct timespec at = {(time_t)(t / 1000000000ull), (long)(t % 1000000000ull)}; while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, 0) == EINTR) { } return 0; }
#endif

/* ---- waits until *at is not `was` any more, or for so many milliseconds */
#ifdef __EMSCRIPTEN__
static inline void host_futex_wait(volatile void *at, uint32_t was, double ms) { emscripten_futex_wait(at, was, ms); }
static inline void host_futex_wake(volatile void *at, int n) { emscripten_futex_wake(at, n); }
#else
#include <linux/futex.h>
#include <sys/syscall.h>
static inline void host_futex_wait(volatile void *at, uint32_t was, double ms) { struct timespec t = {(time_t)(ms / 1e3), (long)(ms * 1e6) % 1000000000}; syscall(SYS_futex, at, FUTEX_WAIT_PRIVATE, was, &t, 0, 0); }
static inline void host_futex_wake(volatile void *at, int n) { syscall(SYS_futex, at, FUTEX_WAKE_PRIVATE, n, 0, 0, 0); }
#endif

/* ---- threads and memory */
typedef uintptr_t vm_address_t, vm_size_t;
typedef uint32_t mach_port_t, mach_msg_type_number_t, natural_t, vm_prot_t, task_t, thread_act_t, thread_t;
typedef uint64_t mach_vm_address_t, mach_vm_size_t; typedef int kern_return_t;
#define KERN_SUCCESS 0
#define MACH_PORT_NULL 0
static inline mach_port_t mach_task_self(void) { return 1; }
uint32_t host_tid(void);                         /* small numbers, one for each thread */
uint32_t host_tid_of(pthread_t t);
static inline mach_port_t mach_thread_self(void) { return host_tid(); }
static inline int mach_port_deallocate(mach_port_t t, mach_port_t p) { (void)t; (void)p; return 0; }
static inline uint32_t pthread_mach_thread_np(pthread_t t) { return host_tid_of(t); }
typedef int qos_class_t;
#define QOS_CLASS_USER_INTERACTIVE 0x21
#define QOS_CLASS_USER_INITIATED 0x19
#define QOS_CLASS_DEFAULT 0x15
#define QOS_CLASS_UTILITY 0x11
#define QOS_CLASS_BACKGROUND 0x09
static inline int pthread_set_qos_class_self_np(qos_class_t q, int r) { (void)q; (void)r; return 0; }

/* ---- the program file's sections: the natives' table is the only one read */
struct mach_header_64 { int none; }; extern const struct mach_header_64 _mh_execute_header;
#include <string.h>
#define HOST_SECTION(n) extern const uint8_t __start_##n[] __attribute__((weak, visibility("hidden"))), __stop_##n[] __attribute__((weak, visibility("hidden")));
HOST_SECTION(pe2nat) HOST_SECTION(w64nat) HOST_SECTION(a64thk)
static inline uint8_t *getsectiondata(const void *h, const char *seg, const char *sect, unsigned long *sz) {
    (void)h; (void)seg;
#define HOST_GET(n) if (!strcmp(sect, #n)) { *sz = (unsigned long)(__stop_##n - __start_##n); return (uint8_t *)__start_##n; }
    HOST_GET(pe2nat) HOST_GET(w64nat) HOST_GET(a64thk) *sz = 0; return 0; }
static inline uint8_t *getsegmentdata(const void *h, const char *seg, unsigned long *sz) { (void)h; (void)seg; *sz = 0; return 0; }
static inline const void *_dyld_get_image_header(uint32_t i) { (void)i; return &_mh_execute_header; }
static inline int _NSGetExecutablePath(char *p, uint32_t *n) { (void)p; (void)n; return -1; }
static inline char ***_NSGetArgv(void) { static char *none[1], **v = none; return &v; }
#define VM_PROT_READ 1
#define VM_PROT_WRITE 2
#define VM_PROT_EXECUTE 4
#define VM_PROT_COPY 16
static inline int vm_protect(mach_port_t t, vm_address_t a, vm_size_t n, int m, int p) { (void)t; (void)a; (void)n; (void)m; (void)p; return 0; }
static inline int backtrace(void **b, int n) { (void)b; (void)n; return 0; }
static inline void backtrace_symbols_fd(void *const *b, int n, int fd) { (void)b; (void)n; (void)fd; }
#ifdef __EMSCRIPTEN__
static inline uint32_t arc4random(void) { uint32_t v; getentropy(&v, 4); return v; }
static inline void arc4random_buf(void *p, size_t n) { uint8_t *b = p; while (n) { size_t k = n > 256 ? 256 : n; getentropy(b, k); b += k; n -= k; } }
#define pthread_setname_np(n) ((void)(n), 0)        /* threads have no names here */
#else
#define pthread_setname_np(n) pthread_setname_np(pthread_self(), n)
static inline size_t pthread_get_stacksize_np(pthread_t t) { pthread_attr_t a; void *lo; size_t n = 0; pthread_getattr_np(t, &a); pthread_attr_getstack(&a, &lo, &n); pthread_attr_destroy(&a); return n; }
static inline void *pthread_get_stackaddr_np(pthread_t t) { pthread_attr_t a; void *lo; size_t n = 0; pthread_getattr_np(t, &a); pthread_attr_getstack(&a, &lo, &n); pthread_attr_destroy(&a); return (char *)lo + n; }   /* its upper end */
#endif
int pthread_main_np(void);
#define st_atimespec st_atim
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim
#define st_birthtimespec st_ctim                 /* these files have no date of their own creation */
#define SO_NOSIGPIPE 0
