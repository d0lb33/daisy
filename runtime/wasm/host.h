/* What the runtime's C files expect of a Mac, for a browser: included before every one of them (tools/build_web.py). Only
   what they call is here. The headers in include/ are empty but for their names, and lead here. */
#pragma once
#define _GNU_SOURCE 1
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>
#define greg_t sys_greg_t                     /* the program's registers have this name (runtime/arm64/x86cpu.h) */
#include <signal.h>
#undef greg_t
#include <time.h>
#include <unistd.h>
#include <emscripten/threading.h>

/* ---- time: one nanosecond is one tick */
typedef struct { uint32_t numer, denom; } mach_timebase_info_data_t;
static inline int mach_timebase_info(mach_timebase_info_data_t *t) { t->numer = t->denom = 1; return 0; }
static inline uint64_t mach_absolute_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
static inline uint64_t clock_gettime_nsec_np(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
void web_rest(uint64_t ns);                      /* runtime/wasm/web_host.c */
static inline int mach_wait_until(uint64_t t) { uint64_t n = mach_absolute_time(); if (t > n) web_rest(t - n); return 0; }

/* ---- threads and memory */
typedef uint32_t mach_port_t, vm_address_t, vm_size_t, mach_msg_type_number_t, natural_t, vm_prot_t, task_t, thread_act_t, thread_t;
typedef uint64_t mach_vm_address_t, mach_vm_size_t; typedef int kern_return_t;
#define KERN_SUCCESS 0
#define MACH_PORT_NULL 0
static inline mach_port_t mach_task_self(void) { return 1; }
uint32_t web_tid(void);                          /* small numbers, one for each thread */
uint32_t web_tid_of(pthread_t t);
static inline mach_port_t mach_thread_self(void) { return web_tid(); }
static inline int mach_port_deallocate(mach_port_t t, mach_port_t p) { (void)t; (void)p; return 0; }
static inline uint32_t pthread_mach_thread_np(pthread_t t) { return web_tid_of(t); }
typedef int qos_class_t;
#define QOS_CLASS_USER_INTERACTIVE 0x21
#define QOS_CLASS_USER_INITIATED 0x19
#define QOS_CLASS_DEFAULT 0x15
#define QOS_CLASS_UTILITY 0x11
#define QOS_CLASS_BACKGROUND 0x09
static inline int pthread_set_qos_class_self_np(qos_class_t q, int r) { (void)q; (void)r; return 0; }

/* ---- the program file's sections: the natives' table is the only one read */
struct mach_header_64 { int none; }; extern const struct mach_header_64 _mh_execute_header;
extern const uint8_t __start_pe2nat[] __attribute__((weak)), __stop_pe2nat[] __attribute__((weak));
static inline uint8_t *getsectiondata(const void *h, const char *seg, const char *sect, unsigned long *sz) {
    (void)h; (void)seg; if (sect[0] != 'p') { *sz = 0; return 0; }
    *sz = (unsigned long)(__stop_pe2nat - __start_pe2nat); return (uint8_t *)__start_pe2nat; }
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
static inline uint32_t arc4random(void) { uint32_t v; getentropy(&v, 4); return v; }
static inline void arc4random_buf(void *p, size_t n) { uint8_t *b = p; while (n) { size_t k = n > 256 ? 256 : n; getentropy(b, k); b += k; n -= k; } }
int pthread_main_np(void);
#define pthread_setname_np(n) ((void)(n), 0)        /* threads have no names here */
#define st_atimespec st_atim
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim
#define st_birthtimespec st_ctim                 /* the browser's files have no date of their own creation */
#define SO_NOSIGPIPE 0
