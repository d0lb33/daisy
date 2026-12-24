// The last Release frees a resource, but not while the device, a surface of it or a state block still holds it.
#define DAISY_IOS_D3D9 1
#include "../../runtime/d3d9_device.m"
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>

const char *pe2_root;
uint8_t *pe2_mem;
uint32_t pe2_d3d9_obj; uint64_t pe2_img_lo, pe2_img_hi;
uint32_t pe2_native_addr(const char *dll, const char *name) { return 4; }
void pe2_window_size(gp h, int *w, int *hh) { *w = *hh = 64; }
void pe2_set_mode(gp h, int w, int hh) {}

#define CALL(iface, m, ...) n_##iface##_##m((uint32_t[8]){__VA_ARGS__})
static uint32_t *out;                               /* guest memory for returned pointers and lock results */
static device *d;
static void frame(void) { cmd_commit(d, 1); while (d->done < d->submit) usleep(50); cmd_begin(d); res_sweep(d); }
static uint32_t texture(int size, int levels) { assert(!CALL(IDirect3DDevice9, CreateTexture, d->obj, size, size, levels, 0, 21, 1, A32(out))); return out[0]; }
static void fill(uint32_t t, int size, uint32_t v) {
    assert(!CALL(D3DTexture, LockRect, t, 0, A32(out), 0, 0));
    uint32_t *p = P(out[1]); for (int i = 0; i < size * size; i++) p[i] = v;
    CALL(D3DTexture, UnlockRect, t, 0);
}
static uint32_t buffer(int size) { assert(!CALL(IDirect3DDevice9, CreateVertexBuffer, d->obj, size, 0x200, 0, 0, A32(out))); return out[0]; }
static int64_t used(void) { return g_mem_tex + g_mem_shadow + g_mem_buf; }
static void *churn(void *x) { uint32_t *t = x; for (int i = 0; i < 1000; i++) { CALL(D3DTexture, AddRef, t[i % 64]); CALL(D3DTexture, Release, t[i % 64]); } for (int i = 0; i < 64; i++) CALL(D3DTexture, Release, t[i]); return 0; }

int main(void) {
    @autoreleasepool {
        pe2_mem = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0); assert(pe2_mem != MAP_FAILED);
        out = lo_alloc(64, 1);
        d = g_dev = calloc(1, sizeof *d); d->dev = MTLCreateSystemDefaultDevice(); d->q = [d->dev newCommandQueue];
        d->layer = [[CAMetalLayer layer] retain]; d->obj = LO32(com_new(com_vtable("IDirect3DDevice9", DEV_M, 119), 16));
        d->pp[0] = d->pp[1] = 64; d->pp[2] = 21; d->pp[8] = 1; d->pp[9] = 1; d->pp[10] = 75;
        cmd_begin(d); make_backbuffer(d); state_defaults(d); frame();
        int64_t base = used();

        /* a program that loads as it goes */
        int64_t most = 0;
        for (int i = 0; i < 3000; i++) @autoreleasepool {
            uint32_t t = texture(128, 1), b = buffer(4096 + 512 * (i % 40)); fill(t, 128, i);
            assert(CALL(D3DTexture, Release, t) == 0); assert(CALL(D3DVB, Release, b) == 0);
            if (i % 10 == 9) frame();
            if (used() > most) most = used();
        }
        assert(most - base < 24 << 20);
        for (int i = 0; i < 130; i++) @autoreleasepool { frame(); }
        assert(used() == base && !d->free_bk && !g_mem_idle);

        /* bound: kept, and still the same picture; unbound: freed */
        uint32_t t = texture(64, 1); fill(t, 64, 0xff112233); CALL(IDirect3DDevice9, SetTexture, d->obj, 0, t); CALL(D3DTexture, Release, t);
        frame(); frame(); assert(R(t)->tex && used() > base);
        CALL(IDirect3DDevice9, GetTexture, d->obj, 0, A32(out)); assert(out[0] == t && R(t)->ref == 1);       /* taken up again */
        CALL(IDirect3DDevice9, SetTexture, d->obj, 0, 0); frame(); assert(R(t)->tex);
        /* freed while a command buffer that is not yet sent copies from it */
        id<MTLBuffer> b = [d->dev newBufferWithLength:64 * 64 * 4 options:MTLResourceStorageModeShared];
        id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder];
        [be copyFromTexture:R(t)->tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(64, 64, 1) toBuffer:b destinationOffset:0 destinationBytesPerRow:256 destinationBytesPerImage:0];
        [be endEncoding];
        CALL(D3DTexture, Release, t); res_sweep(d); assert(!R(t)->tex && used() == base);
        frame(); for (int i = 0; i < 64 * 64; i++) assert(((uint32_t *)b.contents)[i] == 0xff112233);
        assert(CALL(D3DTexture, Release, t) == 0); frame();                                   /* one Release too many */

        /* a surface keeps its texture, and GetContainer counts */
        t = texture(64, 0); CALL(D3DTexture, GetSurfaceLevel, t, 1, A32(out)); uint32_t s = out[0];
        CALL(D3DTexture, Release, t); frame(); assert(R(t)->tex);
        CALL(D3DSurface, GetContainer, s, 0, A32(out)); assert(out[0] == t);
        CALL(D3DSurface, Release, s); frame(); assert(R(t)->tex);
        CALL(D3DTexture, Release, t); frame(); assert(!R(t)->tex && used() == base);

        /* a target that is still set */
        CALL(IDirect3DDevice9, CreateRenderTarget, d->obj, 64, 64, 21, 0, 0, 0, A32(out)); s = out[0];
        CALL(IDirect3DDevice9, SetRenderTarget, d->obj, 1, s); CALL(D3DSurface, Release, s); frame(); assert(R(s)->parent->tex);
        CALL(IDirect3DDevice9, SetRenderTarget, d->obj, 1, 0); frame(); assert(used() == base);

        /* a state block puts back what the program has released since */
        t = texture(64, 1); uint32_t vb = buffer(256); CALL(IDirect3DDevice9, SetTexture, d->obj, 2, t); CALL(IDirect3DDevice9, SetStreamSource, d->obj, 0, vb, 0, 16);
        CALL(IDirect3DDevice9, CreateStateBlock, d->obj, 1, A32(out)); uint32_t sb = out[0];
        CALL(IDirect3DDevice9, SetTexture, d->obj, 2, 0); CALL(IDirect3DDevice9, SetStreamSource, d->obj, 0, 0, 0, 0);
        CALL(D3DTexture, Release, t); CALL(D3DVB, Release, vb); frame(); assert(R(t)->tex && R(vb)->bk);
        CALL(D3DStateBlock, Apply, sb); assert(d->s.tex[2] == t && d->s.stream[0] == vb);
        CALL(D3DStateBlock, Release, sb); frame(); assert(R(t)->tex && R(vb)->bk);
        CALL(IDirect3DDevice9, SetTexture, d->obj, 2, 0); CALL(IDirect3DDevice9, SetStreamSource, d->obj, 0, 0, 0, 0); frame(); assert(!R(t)->tex && !R(vb)->bk);

        /* released on other threads while frames go on */
        uint32_t many[4][64]; pthread_t th[4];
        for (int i = 0; i < 4; i++) for (int k = 0; k < 64; k++) many[i][k] = texture(32, 1);
        for (int i = 0; i < 4; i++) pthread_create(&th[i], 0, churn, many[i]);
        for (int i = 0; i < 50; i++) @autoreleasepool { frame(); }
        for (int i = 0; i < 4; i++) pthread_join(th[i], 0);

        /* a new back buffer replaces the old one, unless the program still holds it */
        CALL(IDirect3DDevice9, GetBackBuffer, d->obj, 0, 0, 0, A32(out)); s = out[0];
        make_backbuffer(d); frame(); assert(R(s)->parent->tex);
        CALL(D3DSurface, Release, s);
        for (int i = 0; i < 130; i++) @autoreleasepool { frame(); }
        assert(used() == base);
        puts("releases ok");
    }
    return 0;
}
