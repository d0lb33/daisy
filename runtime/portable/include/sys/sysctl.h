#pragma once
/* see ../host.h */
#include <stddef.h>
static inline int sysctlbyname(const char *n, void *o, size_t *l, void *w, size_t k) { (void)n; (void)o; (void)l; (void)w; (void)k; return -1; }
static inline int sysctl(int *n, unsigned c, void *o, size_t *l, void *w, size_t k) { (void)n; (void)c; (void)o; (void)l; (void)w; (void)k; return -1; }
