/* Optional Mac app layout. The signed resources hold data only. */
#pragma once
#include <mach-o/dyld.h>
#include <limits.h>

static FILE *open_image_resource(unsigned index) {
    char path[PATH_MAX];
    uint32_t cap = sizeof path;
    if (_NSGetExecutablePath(path, &cap)) return NULL;
    char *leaf = strrchr(path, '/');
    if (!leaf) return NULL;
    size_t left = sizeof path - (leaf - path);
    if ((size_t)snprintf(leaf, left, "/../Resources/GuestImages/m%u.img", index) >= left) return NULL;
    return fopen(path, "rb");
}

static int load_image_resource(void *dst, size_t size, unsigned index) {
    FILE *fp = open_image_resource(index);
    if (!fp) return -1;
    int valid = fread(dst, 1, size, fp) == size && fgetc(fp) == EOF && !ferror(fp);
    fclose(fp);
    return valid ? 0 : -1;
}

/* Only report whether the build image is still representative. Never log guest bytes. */
static void report_missing_block(const a64_reg *r, uint64_t target) {
    if (!r) return;
    uint64_t offset = target - r->m->base;
    if (offset >= r->m->size) return;
    unsigned char expected[16];
    size_t n = r->m->size - offset;
    if (n > sizeof expected) n = sizeof expected;
    FILE *fp = open_image_resource((unsigned)(r - app_a64));
    const char *result = "comparison unavailable";
    if (fp) {
        if (!fseeko(fp, (off_t)offset, SEEK_SET) && fread(expected, 1, n, fp) == n) {
            vm_address_t page = (vm_address_t)target;
            vm_size_t len = 0;
            vm_region_basic_info_data_64_t info;
            mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
            mach_port_t obj = MACH_PORT_NULL;
            kern_return_t kr = vm_region_64(mach_task_self(), &page, &len,
                VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &count, &obj);
            if (obj != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), obj);
            if (kr == KERN_SUCCESS && page <= target && len >= n && target - page <= len - n &&
                (info.protection & VM_PROT_READ)) {
                result = memcmp((const void *)(uintptr_t)target, expected, n) == 0 ?
                    "matches build image" : "differs from build image";
            }
        }
        fclose(fp);
    }
    fprintf(stderr, "w64: %s: missing ARM64 block, target (%zu bytes) %s\n", r->m->name, n, result);
}
