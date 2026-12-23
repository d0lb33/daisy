// Unlock copies the locked bytes to the Metal buffer, or all of them when the API does not promise the range.
#define DAISY_IOS_D3D9 1
#include "../../runtime/d3d9_device.m"
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>

const char *pe2_root;
uint8_t *pe2_mem;
uint32_t pe2_d3d9_obj; uint64_t pe2_img_lo, pe2_img_hi;
uint32_t pages_alloc(uint32_t size) { static uint32_t next = 1 << 20; uint32_t at = next; next += size; return at; }
void pages_free(uint32_t addr, uint32_t size) {}

static res *make(device *d, uint32_t usage, uint32_t pool) {
    res *b = calloc(1, sizeof *b); b->size = 256; b->usage = usage; b->pool = pool; b->bk = bk_new(d, 256);
    memset(b->bk->mem, 1, 256); memset(b->bk->buf.contents, 1, 256);
    return b;
}
static void check(res *b, int lo, int hi) {   /* everything in guest memory is 2; only [lo,hi) should have arrived */
    for (int i = 0; i < 256; i++) assert(((uint8_t *)b->bk->buf.contents)[i] == (i >= lo && i < hi ? 2 : 1));
}
int main(void) {
    @autoreleasepool {
        pe2_mem = mmap(0, 1 << 26, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        device *d = g_dev = calloc(1, sizeof *d); d->dev = MTLCreateSystemDefaultDevice();
        struct { uint32_t usage, pool, off, len, flags; int lo, hi; } t[] = {
            {0x200, 0, 16, 32, 0x1000, 16, 48}, {0, 1, 16, 32, 0, 16, 48}, {0x200, 0, 0, 0, 0, 0, 256}, {0x200, 0, 64, 0, 0, 64, 256},
            {0, 0, 16, 32, 0, 0, 256}, {0x200, 0, 200, 0xffffffff, 0, 200, 256}, {0x200, 0, 16, 32, 0x10, 0, 0},
        };
        for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
            res *b = make(d, t[i].usage, t[i].pool);
            buf_lock(b, t[i].off, t[i].len, 4096, t[i].flags); memset(b->bk->mem, 2, 256); buf_unlock(b);
            check(b, t[i].lo, t[i].hi);
        }
        res *b = make(d, 0x200, 0);                 /* two locks before the unlocks: both ranges */
        buf_lock(b, 8, 8, 4096, 0x1000); buf_lock(b, 40, 8, 4096, 0x1000); memset(b->bk->mem, 2, 256); buf_unlock(b); buf_unlock(b);
        check(b, 8, 48);
        puts("buffer locks ok");
    }
    return 0;
}
