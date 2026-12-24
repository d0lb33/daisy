/* Which addresses of this process are free. An iOS app has few, and what else is in the process (the system, a host app
   that loads this one) takes some, so a module's fixed address has to be chosen from what a device really has. */
#pragma once
#include <mach/mach.h>
#include <mach/vm_map.h>
#include <stdint.h>
#include <stdio.h>
#define VMF_MAX 48
typedef struct { uint64_t a, e; } vmf_range;
typedef struct { vmf_range r[VMF_MAX]; int n; uint64_t top; } vmf_map;

#ifdef DAISY_NOT_MAC
static void vmf_scan(vmf_map *m, uint64_t lo, uint64_t least, FILE *log) {
    m->n = 0; uint64_t here = (uint64_t)(uintptr_t)&here; m->top = here >> 39 ? 1ull << 47 : 1ull << 39;      /* the two sizes a device's kernel is built for */
    for (uint64_t at = lo;;) {
        host_region r; int end = !host_region_at(at, &r); uint64_t stop = end ? m->top : r.start;
        if (stop > at && stop - at >= least && m->n < VMF_MAX) m->r[m->n++] = (vmf_range){at, stop};
        if (end) return;
        if (log && r.end - r.start >= 64 << 20) fprintf(log, "vm: used %#llx-%#llx (%llu MB)\n", (unsigned long long)r.start, (unsigned long long)r.end, (unsigned long long)(r.end - r.start) >> 20);
        at = r.end;
    }
}
#else
static uint64_t vmf_top(uint64_t *lo) {
    task_vm_info_data_t t; mach_msg_type_number_t c = TASK_VM_INFO_COUNT;
    return task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&t, &c) == KERN_SUCCESS && c >= TASK_VM_INFO_REV1_COUNT ? (*lo < t.min_address ? *lo = t.min_address : 0, t.max_address) : 0;
}
/* The free ranges of at least `least` bytes from `lo` up. log: also name what takes 64 MB or more. */
static void vmf_scan(vmf_map *m, uint64_t lo, uint64_t least, FILE *log) {
    m->n = 0; m->top = vmf_top(&lo);
    uint64_t at = lo, big = 0, bige = 0; unsigned bigtag = 0;
    for (;;) {
        vm_address_t a = (vm_address_t)at; vm_size_t n = 0; natural_t depth = 0;
        struct vm_region_submap_info_64 i; mach_msg_type_number_t c = VM_REGION_SUBMAP_INFO_COUNT_64;
        int end = vm_region_recurse_64(mach_task_self(), &a, &n, &depth, (vm_region_recurse_info_t)&i, &c) != KERN_SUCCESS || (m->top && a >= m->top);
        uint64_t stop = end ? m->top : (uint64_t)a;
        if (stop > at && stop - at >= least && m->n < VMF_MAX) m->r[m->n++] = (vmf_range){at, stop};
        if (log && bige > big && (end || (uint64_t)a != bige || i.user_tag != bigtag)) {
            if (bige - big >= 64 << 20) fprintf(log, "vm: used %#llx-%#llx (%llu MB, tag %u)\n", big, bige, (bige - big) >> 20, bigtag);
            big = bige = 0;
        }
        if (end) return;
        if (!bige) { big = a; bigtag = i.user_tag; }
        at = bige = (uint64_t)a + n;
    }
}
#endif
/* What is free in both. */
static void vmf_both(vmf_map *out, const vmf_map *x, const vmf_map *y, uint64_t least) {
    out->n = 0; out->top = y->top;
    for (int i = 0; i < x->n; i++) for (int j = 0; j < y->n; j++) {
        uint64_t a = x->r[i].a > y->r[j].a ? x->r[i].a : y->r[j].a, e = x->r[i].e < y->r[j].e ? x->r[i].e : y->r[j].e;
        if (e > a && e - a >= least && out->n < VMF_MAX) out->r[out->n++] = (vmf_range){a, e};
    }
}
static size_t vmf_text(char *s, size_t cap, const vmf_map *m, const char *sep) {
    size_t k = 0; if (cap) *s = 0;
    for (int i = 0; i < m->n && k < cap; i++) k += (size_t)snprintf(s + k, cap - k, "%#llx-%#llx (%llu MB)%s", m->r[i].a, m->r[i].e, (m->r[i].e - m->r[i].a) >> 20, sep);
    return k < cap ? k : cap;
}
