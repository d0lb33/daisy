/* What the program's threads get from the system, shared by the PE32 and PE32+ runtimes. */
#pragma once
#include <pthread.h>
#include <pthread/qos.h>
#include <stdint.h>
/* A priority as a macOS or iOS class, which decides the kind of core a thread runs on, how much power it may use and how
   exactly a sleep ends. A thread can only set its own. */
static inline void thread_qos(int p) {
    if (p > 0) pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    else if (p >= -1) pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 5 * p);
    else pthread_set_qos_class_self_np(p <= -15 ? QOS_CLASS_UTILITY : QOS_CLASS_DEFAULT, 0);
}
/* Our own stack for a thread that Windows would give `windows` bytes. The program's calls are calls of the processor on
   arm64 (arm64/pinned.h), each with a frame here that may be larger than the program's own. Only what is used takes memory. */
static inline void thread_stack(pthread_attr_t *a, uint64_t windows) {
    pthread_attr_setstacksize(a, ((windows < 1 << 20 ? 1 << 20 : windows) * 3 + (1 << 20) + 0xffff) & ~0xffffull);
}
