#pragma once
/* see ../host.h */
#include <stddef.h>
#ifndef DAISY_HOST64      /* ../../host64.h has some answers */
static inline int sysctlbyname(const char *n, void *o, size_t *l, void *w, size_t k) { (void)n; (void)o; (void)l; (void)w; (void)k; return -1; }
#endif
static inline int sysctl(int *n, unsigned c, void *o, size_t *l, void *w, size_t k) { (void)n; (void)c; (void)o; (void)l; (void)w; (void)k; return -1; }
