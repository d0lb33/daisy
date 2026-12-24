/* The Direct3D 11 and DXGI calls of 64-bit programs, written on Metal. Shaders come only from the built library
   (W64_SHADERS folder or the app's Resources: shaders.metallib + shaders.json); the app cannot make them. */
#include "w64.h"
#include <TargetConditionals.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
typedef UIView W64NativeView;
typedef UIWindow W64NativeWindow;
#else
#import <Cocoa/Cocoa.h>
typedef NSView W64NativeView;
typedef NSWindow W64NativeWindow;
#endif
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "d3d11_vtbl.h"
#ifdef DAISY_TOUCH_CONTROLLER
#import "PerfMonitor.h"      /* what the HUD and the log are made from */
#include "../runtime/Background.h"
#endif
void *w64_proc_or_missing(const char *dll, const char *name);
#include "d3d11_com.h"
typedef struct { uint32_t fmt, aspect; MTLPixelFormat pf; uint32_t bpp, blk; } fmtinfo;
/* what a shader reads, out of its description once: constant buffers, resources, images it writes, samplers */
typedef struct { uint8_t slot, at, tex; uint32_t unit; } bnd;
struct binds { int n[4], lens, ntg; bnd *of[4]; uint32_t tg[16]; MTLSize threads; };
struct obj { void **vt; int ref, kind; const char *iface, *also; obj *res; void *priv;
    id<MTLCommandBuffer> wcb, ucb; /* last GPU work that wrote this staging resource, and that read it */ /* buffer */ id<MTLBuffer> buf; uint32_t size, usage, bind, cpu, misc, stride; void *shadow;
    /* texture */ id<MTLTexture> tex; uint32_t w, h, d, mips, arr, fmt, samples, dim; id<MTLBuffer> stg; uint32_t stgoff[512], stgpitch[16], skip;   /* skip: the largest levels, which tex leaves out (halved) */
    /* view */ uint32_t vfmt, first, num, vmip, vslice, vcount, vdim, desc[8];
    /* shader */ const void *code; uint64_t ncode; id<MTLFunction> fn; NSDictionary *bi; struct binds *tab; id<MTLComputePipelineState> cps; char name[64]; int lazy; struct obj *var[8], *vgs[8];
    /* layout */ struct { char sem[32]; uint32_t idx, fmt, slot, off, cls, step; } el[32]; int nel;
    /* state */ uint32_t st[72]; id<MTLDepthStencilState> dss; id<MTLSamplerState> ss;
    /* query */ uint32_t qtype; uint64_t qser; int polls; uint32_t qoff[16]; int nq; uint64_t qval;
    /* swap chain */ W64NativeWindow *win; CAMetalLayer *layer; obj *back; };
static id<MTLDevice> g_dev; static id<MTLCommandQueue> g_q; static id<MTLCommandBuffer> g_cb, g_last; static id<MTLRenderCommandEncoder> g_re; static id<MTLComputeCommandEncoder> g_ce; static id<MTLLibrary> g_lib; static NSDictionary *g_bind;
static obj *g_device, *g_ctx; static NSMutableDictionary *g_pso; static id<MTLBuffer> g_vis; static uint32_t g_visn; static id<MTLSamplerState> g_defsamp;
/* Metal hands out command buffers, encoders and descriptors that live until the thread's autorelease pool ends, and a
   program's own threads have none: every pass and every command buffer stayed for good, with the memory the driver had
   given it (1 GB after a minute in a Unity menu). Each call from the program that makes such objects gets a pool. */
void *objc_autoreleasePoolPush(void); void objc_autoreleasePoolPop(void *);
static inline void pool_end(void **p) { objc_autoreleasePoolPop(*p); }
#define POOL __attribute__((cleanup(pool_end), unused)) void *pool_ = objc_autoreleasePoolPush()
static int g_keyed;   /* pso(): the formats of the bound targets are in its key */
static void end_enc(void) { g_keyed = 0; if (g_re) { [g_re endEncoding]; [g_re release]; g_re = nil; } if (g_ce) { [g_ce endEncoding]; [g_ce release]; g_ce = nil; } }
#include "d3d11_state.h"
static WINAPI64 uint32_t c_release(obj *o) {
    uint32_t r = __sync_sub_and_fetch(&o->ref, 1); if (r || o->kind == K_DEV || o->kind == K_CTX || o->kind == K_FACTORY || o->kind == K_ADAPTER) return r;
    [o->buf release]; [o->tex release]; [o->stg release]; [o->dss release]; [o->ss release]; [o->fn release]; [o->cps release]; [o->wcb release]; [o->ucb release]; free(o->shadow); if (o->tab) { for (int i = 0; i < 4; i++) free(o->tab->of[i]); free(o->tab); }
    if (o->res) c_release(o->res);
    unbind(o);
    free(o); return 0; }
/* ---- formats */
static fmtinfo fi(uint32_t f, int depth) {
#define F(n, p, b, k) case n: return (fmtinfo){f, 0, MTLPixelFormat##p, b, k};
    if (depth) switch (f) { case 19: case 20: case 44: case 45: case 46: return (fmtinfo){f, 3, MTLPixelFormatDepth32Float_Stencil8, 8, 1}; case 39: case 40: case 41: return (fmtinfo){f, 1, MTLPixelFormatDepth32Float, 4, 1}; case 53: case 54: case 55: case 56: return (fmtinfo){f, 1, MTLPixelFormatDepth16Unorm, 2, 1}; }
    switch (f) {
    F(1, RGBA32Float, 16, 1) F(2, RGBA32Float, 16, 1) F(3, RGBA32Uint, 16, 1) F(4, RGBA32Sint, 16, 1) F(9, RGBA16Float, 8, 1) F(10, RGBA16Float, 8, 1) F(11, RGBA16Unorm, 8, 1) F(12, RGBA16Uint, 8, 1) F(13, RGBA16Snorm, 8, 1) F(14, RGBA16Sint, 8, 1)
    F(15, RG32Float, 8, 1) F(16, RG32Float, 8, 1) F(17, RG32Uint, 8, 1) F(18, RG32Sint, 8, 1) F(20, Depth32Float_Stencil8, 8, 1) F(23, RGB10A2Unorm, 4, 1) F(24, RGB10A2Unorm, 4, 1) F(25, RGB10A2Uint, 4, 1) F(26, RG11B10Float, 4, 1)
    F(27, RGBA8Unorm, 4, 1) F(28, RGBA8Unorm, 4, 1) F(29, RGBA8Unorm_sRGB, 4, 1) F(30, RGBA8Uint, 4, 1) F(31, RGBA8Snorm, 4, 1) F(32, RGBA8Sint, 4, 1) F(33, RG16Float, 4, 1) F(34, RG16Float, 4, 1) F(35, RG16Unorm, 4, 1) F(36, RG16Uint, 4, 1) F(37, RG16Snorm, 4, 1) F(38, RG16Sint, 4, 1)
    F(39, R32Float, 4, 1) F(40, Depth32Float, 4, 1) F(41, R32Float, 4, 1) F(42, R32Uint, 4, 1) F(43, R32Sint, 4, 1) F(45, Depth32Float_Stencil8, 8, 1) F(19, Depth32Float_Stencil8, 8, 1) F(21, Depth32Float_Stencil8, 8, 1) F(22, Depth32Float_Stencil8, 8, 1) F(44, Depth32Float_Stencil8, 8, 1) F(46, Depth32Float_Stencil8, 8, 1) F(47, Depth32Float_Stencil8, 8, 1) F(48, RG8Unorm, 2, 1) F(49, RG8Unorm, 2, 1) F(50, RG8Uint, 2, 1) F(51, RG8Snorm, 2, 1) F(52, RG8Sint, 2, 1)
    F(53, R16Float, 2, 1) F(54, R16Float, 2, 1) F(55, Depth16Unorm, 2, 1) F(56, R16Unorm, 2, 1) F(57, R16Uint, 2, 1) F(58, R16Snorm, 2, 1) F(59, R16Sint, 2, 1) F(60, R8Unorm, 1, 1) F(61, R8Unorm, 1, 1) F(62, R8Uint, 1, 1) F(63, R8Snorm, 1, 1) F(64, R8Sint, 1, 1) F(65, A8Unorm, 1, 1) F(67, RGB9E5Float, 4, 1)
    F(70, BC1_RGBA, 8, 4) F(71, BC1_RGBA, 8, 4) F(72, BC1_RGBA_sRGB, 8, 4) F(73, BC2_RGBA, 16, 4) F(74, BC2_RGBA, 16, 4) F(75, BC2_RGBA_sRGB, 16, 4) F(76, BC3_RGBA, 16, 4) F(77, BC3_RGBA, 16, 4) F(78, BC3_RGBA_sRGB, 16, 4) F(79, BC4_RUnorm, 8, 4) F(80, BC4_RUnorm, 8, 4) F(81, BC4_RSnorm, 8, 4)
    F(82, BC5_RGUnorm, 16, 4) F(83, BC5_RGUnorm, 16, 4) F(84, BC5_RGSnorm, 16, 4) F(87, BGRA8Unorm, 4, 1) F(88, BGRA8Unorm, 4, 1) F(90, BGRA8Unorm, 4, 1) F(91, BGRA8Unorm_sRGB, 4, 1) F(92, BGRA8Unorm, 4, 1) F(93, BGRA8Unorm_sRGB, 4, 1) F(94, BC6H_RGBUfloat, 16, 4) F(95, BC6H_RGBUfloat, 16, 4) F(96, BC6H_RGBFloat, 16, 4) F(97, BC7_RGBAUnorm, 16, 4) F(98, BC7_RGBAUnorm, 16, 4) F(99, BC7_RGBAUnorm_sRGB, 16, 4)
    }
    return (fmtinfo){f, 0, MTLPixelFormatInvalid, 0, 1}; }
static MTLVertexFormat vf(uint32_t f) { switch (f) { case 2: return MTLVertexFormatFloat4; case 3: return MTLVertexFormatUInt4; case 4: return MTLVertexFormatInt4; case 6: return MTLVertexFormatFloat3; case 7: return MTLVertexFormatUInt3; case 8: return MTLVertexFormatInt3; case 10: return MTLVertexFormatHalf4; case 11: return MTLVertexFormatUShort4Normalized; case 12: return MTLVertexFormatUShort4; case 13: return MTLVertexFormatShort4Normalized; case 14: return MTLVertexFormatShort4; case 16: return MTLVertexFormatFloat2; case 17: return MTLVertexFormatUInt2; case 18: return MTLVertexFormatInt2; case 24: return MTLVertexFormatUInt1010102Normalized; case 28: return MTLVertexFormatUChar4Normalized; case 30: return MTLVertexFormatUChar4; case 31: return MTLVertexFormatChar4Normalized; case 32: return MTLVertexFormatChar4; case 34: return MTLVertexFormatHalf2; case 35: return MTLVertexFormatUShort2Normalized; case 36: return MTLVertexFormatUShort2; case 37: return MTLVertexFormatShort2Normalized; case 38: return MTLVertexFormatShort2; case 41: return MTLVertexFormatFloat; case 42: return MTLVertexFormatUInt; case 43: return MTLVertexFormatInt; case 49: return MTLVertexFormatUChar2Normalized; case 50: return MTLVertexFormatUChar2; case 54: return MTLVertexFormatHalf; case 56: return MTLVertexFormatUShortNormalized; case 57: return MTLVertexFormatUShort; case 61: return MTLVertexFormatUCharNormalized; case 62: return MTLVertexFormatUChar; case 87: return MTLVertexFormatUChar4Normalized_BGRA; default: return MTLVertexFormatInvalid; } }
static uint32_t fsize(uint32_t f) { if (f >= 5 && f <= 8) return 12; return fi(f, 0).bpp; }
/* ---- commands */
/* Optional D3D11 performance samples. The render thread never waits on a
   timing query. Completed command buffer totals can lag by in-flight work. */
static int timing;
static uint64_t gpu_ns, gpu_count, wait_ns, limit_ns;
static unsigned passes, maps, draws;
static void time_buffer(id<MTLCommandBuffer> b) {
    [b addCompletedHandler:^(id<MTLCommandBuffer> done) {
        double dt = done.GPUEndTime - done.GPUStartTime;
        if (dt > 0) {
            __atomic_fetch_add(&gpu_ns, (uint64_t)(dt * 1e9), __ATOMIC_RELAXED);
            __atomic_fetch_add(&gpu_count, 1, __ATOMIC_RELAXED);
        }
    }];
}
static void time_wait(id<MTLCommandBuffer> b) {
    uint64_t start = timing ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
    [b waitUntilCompleted];
    if (timing) wait_ns += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
}
static void time_present(void) {
    static uint64_t then;
    static unsigned frames;
    static double worst;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    static uint64_t prev;
    if (!then) { then = prev = now; return; }
    double ms = (now - prev) * 1e-6;
    prev = now;
    if (ms > worst) worst = ms;
    if (++frames < 120) return;
    double span = (now - then) * 1e-6;
    uint64_t gpu = __atomic_exchange_n(&gpu_ns, 0, __ATOMIC_RELAXED);
    uint64_t buffers = __atomic_exchange_n(&gpu_count, 0, __ATOMIC_RELAXED);
    fprintf(stderr, "d3d11 timing: %.1f fps, %.2f ms/frame, worst %.1f, GPU sum %.2f, waits %.2f, limit %.2f, %.1f buffers, %.1f passes, %.1f maps, %.1f draws\n",
            frames * 1000.0 / span, span / frames, worst, gpu * 1e-6 / frames, wait_ns * 1e-6 / frames,
            limit_ns * 1e-6 / frames, (double)buffers / frames, (double)passes / frames,
            (double)maps / frames, (double)draws / frames);
    wait_ns = limit_ns = passes = maps = draws = frames = 0;
    then = now; worst = 0;
}
#ifdef DAISY_TOUCH_CONTROLLER
#define NEXT_DRAWABLE(l) daisy_next_drawable(l)
#define WAIT_FRONT() daisy_wait_front()
#define FRAME_SHOWN() daisy_frame_shown()
#define SHOW(c, d) daisy_show(c, d)
#define GPU_TIME(c) [c addCompletedHandler:^(id<MTLCommandBuffer> done) { daisy_gpu_ran(done.GPUStartTime, done.GPUEndTime); }]
#else
#define NEXT_DRAWABLE(l) [l nextDrawable]
#define WAIT_FRONT() (void)0
#define FRAME_SHOWN() (void)0
#define SHOW(c, d) [c presentDrawable:d]
#define GPU_TIME(c) (void)0
#endif
static int nclr; static void clears(void);
/* Command buffers are numbered as they are committed: g_ser is the number of the one being filled, g_done the last that finished. */
static uint64_t g_ser = 1; static _Atomic uint64_t g_done; static pthread_mutex_t g_donem = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_donec = PTHREAD_COND_INITIALIZER;
static void numbered(id<MTLCommandBuffer> c) { uint64_t n = g_ser++; [c addCompletedHandler:^(id<MTLCommandBuffer> b) { pthread_mutex_lock(&g_donem); if (g_done < n) g_done = n; pthread_cond_broadcast(&g_donec); pthread_mutex_unlock(&g_donem); }]; }
/* A constant, vertex or index buffer the program discards comes back once the GPU is past everything that could read it. Making a new one
   for each Map is a call into the kernel, thousands of times a frame. */
static struct { NSUInteger len; struct { id<MTLBuffer> b; uint64_t ser; } *q; uint32_t at, n, cap; } g_pool[256]; static uint64_t g_pooled;
static id<MTLBuffer> renewed(id<MTLBuffer> old, uint32_t bind) {   /* takes old, gives one of the same length with undefined contents */
    NSUInteger len = old.length; uint32_t h = (uint32_t)(len >> 8) * 2654435761u >> 24, k = 0; while (k < 256 && g_pool[(h + k) & 255].len && g_pool[(h + k) & 255].len != len) k++;
    if (k == 256 || bind & ~7u) { [old release]; return [g_dev newBufferWithLength:len options:MTLResourceStorageModeShared]; }
    typeof(&g_pool[0]) p = &g_pool[(h + k) & 255]; p->len = len; id<MTLBuffer> b = nil; if (p->n && p->q[p->at].ser <= g_done) { b = p->q[p->at].b; p->at = (p->at + 1) % p->cap; p->n--; g_pooled -= len; }
    if (g_pooled + len > 64u << 20) [old release]; else {
        if (p->n == p->cap) { uint32_t c = p->cap ? 2 * p->cap : 8; typeof(p->q) q = malloc(c * sizeof *q); for (uint32_t i = 0; i < p->n; i++) q[i] = p->q[(p->at + i) % p->cap]; free(p->q); p->q = q; p->cap = c; p->at = 0; }
        uint32_t e = (p->at + p->n++) % p->cap; p->q[e].b = old; p->q[e].ser = g_ser; g_pooled += len; }
    return b ? b : [g_dev newBufferWithLength:len options:MTLResourceStorageModeShared]; }
static id<MTLCommandBuffer> cb(void) { if (nclr) clears(); if (!g_cb) g_cb = [[g_q commandBuffer] retain]; return g_cb; }
static void flush(int wait) { end_enc(); if (nclr) clears(); if (g_cb) { if (timing) time_buffer(g_cb); numbered(g_cb); GPU_TIME(g_cb); [g_cb commit]; [g_last release]; g_last = g_cb; g_cb = nil; } if (wait && g_last) { time_wait(g_last); if (g_last.status == MTLCommandBufferStatusError) fprintf(stderr, "d3d11: GPU error: %s\n", g_last.error.localizedDescription.UTF8String); } }
static id<MTLBlitCommandEncoder> blit(void) { end_enc(); return [cb() blitCommandEncoder]; }
static uint32_t mipd(uint32_t v, uint32_t m) { v >>= m; return v ? v : 1; }
static void pitch(const obj *t, uint32_t m, uint32_t *row, uint32_t *rows) { fmtinfo f = fi(t->fmt, t->bind & 0x40); *row = (mipd(t->w, m) + f.blk - 1) / f.blk * f.bpp; *rows = (mipd(t->h, m) + f.blk - 1) / f.blk; }
/* ---- creation */
static uint32_t mkbuffer(const uint32_t *d, void **init, obj **out) { POOL;
    if (!out) return 1; obj *o = mk(K_BUF, "ID3D11Buffer", "ID3D11DeviceChild ID3D11Resource"); o->size = d[0]; o->usage = d[1]; o->bind = d[2]; o->cpu = d[3]; o->misc = d[4]; o->stride = d[5];
    o->buf = [g_dev newBufferWithLength:(d[0] + 255) & ~255u options:MTLResourceStorageModeShared]; if (init && init[0]) memcpy(o->buf.contents, init[0], d[0]);
    *out = o; return 0; }
M(ID3D11Device, CreateBuffer, uint32_t, obj *t, const uint32_t *d, void **init, obj **out) { return mkbuffer(d, init, out); }
/* D3D11 creates resources from any thread. A texture's initial data is written through its own command buffer, committed
   at once: the queue runs it before any later frame, and the context's encoder (another thread's) is never touched.
   Sharing it made a loader thread end the render thread's pass and encode into the same buffer: random driver crashes. */
/* Where the system allows the app too little memory (iOS stops it at the limit), a large detailed texture leaves out its
   largest level: a quarter of the memory for half the sharpness. The program still sees the texture it made; what it
   writes to that level is dropped. Only compressed pictures with all their levels that nothing draws into: a smaller
   copy of the same picture is there already, and the coordinates a shader samples with run from 0 to 1. */
uint64_t w64_memory_limit(void);
static int halved(const obj *o, uint32_t blk) {
    static int on = -1;
    if (on < 0) { uint64_t m = w64_memory_limit(); const char *e = getenv("W64_HALF_TEXTURES"); on = e ? atoi(e) != 0 : m && m < 4608ull << 20; if (on) fprintf(stderr, "d3d11: %llu MB allowed for everything: textures of 1024 and more are kept at half their size\n", (unsigned long long)(m >> 20)); }
    uint32_t big = o->w > o->h ? o->w : o->h, small = o->w > o->h ? o->h : o->w;
    return on && blk > 1 && o->dim == 2 && o->usage < 2 && o->bind == 8 && !(o->misc & ~4u) && o->samples == 1 && big >= 1024 && small >= 16 && o->mips > 4;
}
static __thread int t_creating; static __thread id<MTLCommandBuffer> t_last;   /* this thread's last committed upload */
static void upload(obj *o, uint32_t sub, const uint8_t *p, uint32_t rowp, uint32_t slp, const uint32_t *box) {
    uint32_t m = sub % o->mips, a = sub / o->mips; if (m < o->skip) return; fmtinfo f = fi(o->fmt, o->bind & 0x40); uint32_t x = box ? box[0] : 0, y = box ? box[1] : 0, z = box ? box[2] : 0, w = box ? box[3] - x : mipd(o->w, m), h = box ? box[4] - y : mipd(o->h, m), d = box ? box[5] - z : o->dim == 3 ? mipd(o->d, m) : 1;
    uint32_t row = (w + f.blk - 1) / f.blk * f.bpp, rows = (h + f.blk - 1) / f.blk; id<MTLBuffer> b = [g_dev newBufferWithLength:(NSUInteger)row * rows * d options:MTLResourceStorageModeShared];
    /* a loader thread can have many uploads in flight, each holding its staging buffer until the GPU runs it, and then a
       large staging buffer is refused (FFXIV: three 4 MB BC7 textures lost). Wait for this thread's last upload, try
       again, and if that still fails send the rows in two halves. */
    if (!b && o->tex && t_last) { time_wait(t_last); [t_last release]; t_last = nil; b = [g_dev newBufferWithLength:(NSUInteger)row * rows * d options:MTLResourceStorageModeShared]; }
    if (!b && o->tex && rows > 1 && o->tex.pixelFormat != MTLPixelFormatDepth32Float_Stencil8) { uint32_t hr = rows / 2, bx[6] = {x, y, z, x + w, y + hr * f.blk, z + d}; upload(o, sub, p, rowp, slp, bx);
        bx[1] = y + hr * f.blk; bx[4] = y + h; upload(o, sub, p + (size_t)hr * rowp, rowp, slp, bx); return; }
    if (!b || !o->tex) { fprintf(stderr, "d3d11: upload skipped: format %u %ux%ux%u, bytes %u, texture %s\n", o->fmt, w, h, d, row * rows * d, o->tex ? "ok" : "MISSING"); [b release]; return; }
    if (o->tex.pixelFormat != MTLPixelFormatDepth32Float_Stencil8) for (uint32_t k = 0; k < d; k++) for (uint32_t r = 0; r < rows; r++) memcpy((uint8_t *)b.contents + (NSUInteger)(k * rows + r) * row, p + (size_t)k * slp + (size_t)r * rowp, row);
    if (o->tex.pixelFormat == MTLPixelFormatDepth32Float_Stencil8) {
        /* depth+stencil storage takes only a depth plane of floats (Metal refuses a plain copy; the driver crashed on one).
           D24S8 data (formats 44-47) is 4 bytes a texel: 24-bit depth scaled to float. 32-bit depth formats (19-22) carry
           the float in the first 4 of 8 bytes. Stencil initial data is dropped. */
        int d24 = o->fmt >= 44 && o->fmt <= 47; uint32_t sb = d24 ? 4 : 8; [b release]; b = [g_dev newBufferWithLength:(NSUInteger)w * h * d * 4 options:MTLResourceStorageModeShared]; float *df = b.contents;
        for (uint32_t k = 0; k < d; k++) for (uint32_t r = 0; r < h; r++) for (uint32_t c = 0; c < w; c++) { const uint8_t *q = p + (size_t)k * slp + (size_t)r * rowp + (size_t)c * sb;
            df[((size_t)k * h + r) * w + c] = d24 ? (float)(*(const uint32_t *)q & 0xffffff) / 16777215.0f : *(const float *)q; }
        row = w * 4; rows = h;
        /* NVK writes a depth image from a buffer by drawing, and that draw crashes inside a blit pass. Starting depth is
           almost always one value everywhere: set it with a clear instead (what a Windows driver does too). */
        size_t nf = (size_t)w * h * d, i = 1; while (i < nf && df[i] == df[0]) i++;
        if (i == nf && !box) { float v = df[0]; [b release]; id<MTLCommandBuffer> uc = t_creating ? [g_q commandBuffer] : nil; if (!uc) end_enc();
            MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.depthAttachment.texture = o->tex; rp.depthAttachment.level = m; rp.depthAttachment.slice = a;
            rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = v; rp.depthAttachment.storeAction = MTLStoreActionStore;
            rp.stencilAttachment.texture = o->tex; rp.stencilAttachment.level = m; rp.stencilAttachment.slice = a; rp.stencilAttachment.loadAction = MTLLoadActionClear; rp.stencilAttachment.storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> re = [(uc ? uc : cb()) renderCommandEncoderWithDescriptor:rp]; [re endEncoding]; if (uc) [uc commit]; return; }
        static int said; if (!said++) fprintf(stderr, "d3d11: depth initial data that is not one value is not uploaded (format %u)\n", o->fmt);
        [b release]; return;
    }
    static int ul = -1; if (ul < 0) ul = getenv("W64_UPLOADLOG") != 0; if (ul) fprintf(stderr, "d3d11: upload fmt %u -> mtl %lu, %ux%ux%u level %u slice %u, row %u; texture %lux%lu, %lu levels, %lu slices\n", o->fmt, (unsigned long)o->tex.pixelFormat, w, h, d, m, a, row, (unsigned long)o->tex.width, (unsigned long)o->tex.height, (unsigned long)o->tex.mipmapLevelCount, (unsigned long)o->tex.arrayLength);
    id<MTLCommandBuffer> uc = t_creating ? [g_q commandBuffer] : nil; id<MTLBlitCommandEncoder> e = uc ? [uc blitCommandEncoder] : blit(); MTLBlitOption op = o->tex.pixelFormat == MTLPixelFormatDepth32Float_Stencil8 ? MTLBlitOptionDepthFromDepthStencil : MTLBlitOptionNone;
    [e copyFromBuffer:b sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:(NSUInteger)row * rows sourceSize:MTLSizeMake(w, h, d) toTexture:o->tex destinationSlice:a destinationLevel:m - o->skip destinationOrigin:MTLOriginMake(x, y, z) options:op]; [e endEncoding]; if (uc) { [uc commit]; [t_last release]; t_last = [uc retain]; } [b release]; }
/* Whether a texture can be looked at in formats that lay its bits out differently: made without a type, or written as an image.
   Metal keeps what is drawn to any other compressed on the chip, and views that only add or drop sRGB need no permission. */
static int recast(uint32_t fmt, uint32_t bind) { switch (fmt) { case 90: case 92: return bind & 0x80; case 1: case 9: case 15: case 19: case 23: case 27: case 33: case 39: case 44: case 48: case 53: case 60: case 79: case 82: case 94: return 1; } return bind & 0x80 && fmt >= 41 && fmt <= 43; }
static uint32_t mktex(int dim, uint32_t w, uint32_t h, uint32_t dep, uint32_t mips, uint32_t arr, uint32_t fmt, uint32_t samp, uint32_t usage, uint32_t bind, uint32_t cpu, uint32_t misc, uint64_t *init, obj **out) { POOL;
    fmtinfo f = fi(fmt, bind & 0x40); if (f.pf == MTLPixelFormatInvalid) { fprintf(stderr, "d3d11: texture format %u not handled\n", fmt); return E_INVALIDARG; }
    uint32_t mx = w > h ? w : h; if (dim == 3 && dep > mx) mx = dep; uint32_t full = 32 - __builtin_clz(mx); if (!mips) mips = full; if (!out) return 1;
    static const char *const nm[] = {0, "ID3D11Texture1D", "ID3D11Texture2D", "ID3D11Texture3D"}; obj *o = mk(K_TEX, nm[dim], "ID3D11DeviceChild ID3D11Resource");
    o->w = w; o->h = h; o->d = dep; o->mips = mips; o->arr = arr; o->fmt = fmt; o->samples = samp ? samp : 1; o->dim = dim; o->usage = usage; o->bind = bind; o->cpu = cpu; o->misc = misc;
    if (usage == 3 || usage == 2) { uint32_t n = 0; for (uint32_t a = 0; a < arr; a++) for (uint32_t m = 0; m < mips; m++) { uint32_t r, rs; pitch(o, m, &r, &rs); r = (r + 255) & ~255u; o->stgpitch[m] = r; if (a * mips + m < 512) o->stgoff[a * mips + m] = n; n += r * rs * (dim == 3 ? mipd(dep, m) : 1); } o->stg = [g_dev newBufferWithLength:n options:MTLResourceStorageModeShared]; }
    if (usage == 3) { if (init) for (uint32_t s = 0; s < arr * mips; s++) { uint32_t r, rs; pitch(o, s % mips, &r, &rs); for (uint32_t y = 0; y < rs; y++) memcpy((uint8_t *)o->stg.contents + o->stgoff[s] + y * o->stgpitch[s % mips], (uint8_t *)init[2*s] + y * (uint32_t)init[2*s+1], r); } *out = o; return 0; }
    MTLTextureDescriptor *t = [MTLTextureDescriptor new]; t.pixelFormat = f.pf; if (halved(o, f.blk)) o->skip = 1; t.width = mipd(w, o->skip); t.height = mipd(h, o->skip); t.mipmapLevelCount = mips - o->skip; t.storageMode = MTLStorageModePrivate; t.usage = MTLTextureUsageShaderRead | (recast(fmt, bind) ? MTLTextureUsagePixelFormatView : 0) | (bind & 0x60 ? MTLTextureUsageRenderTarget : 0) | (bind & 0x80 ? MTLTextureUsageShaderWrite : 0); if ((bind & 0x80) && (f.pf == MTLPixelFormatR32Uint || f.pf == MTLPixelFormatR32Sint)) { if (@available(macOS 14.0, *)) t.usage |= MTLTextureUsageShaderAtomic; }
    if (misc & 1 && f.blk == 1) t.usage |= MTLTextureUsageRenderTarget;
    if (dim == 3) { t.textureType = MTLTextureType3D; t.depth = dep; } else if (misc & 4) { t.textureType = arr > 6 ? MTLTextureTypeCubeArray : MTLTextureTypeCube; t.arrayLength = arr > 6 ? arr / 6 : 1; } else if (samp > 1) { t.textureType = arr > 1 ? MTLTextureType2DMultisampleArray : MTLTextureType2DMultisample; t.sampleCount = samp; t.arrayLength = arr; } else if (arr > 1) { t.textureType = MTLTextureType2DArray; t.arrayLength = arr; } else t.textureType = MTLTextureType2D;
    o->tex = [g_dev newTextureWithDescriptor:t]; [t release]; if (!o->tex) return E_FAIL;
    if (init) { t_creating = 1; for (uint32_t s = 0; s < arr * mips; s++) if (init[2*s]) upload(o, s, (void *)init[2*s], (uint32_t)init[2*s+1], init[2*s+1] >> 32, 0); t_creating = 0; }
    *out = o; return 0; }
M(ID3D11Device, CreateTexture2D, uint32_t, obj *t, const uint32_t *d, uint64_t *i, obj **o) { return mktex(2, d[0], d[1], 1, d[2], d[3], d[4], d[5], d[7], d[8], d[9], d[10], i, o); }
M(ID3D11Device, CreateTexture1D, uint32_t, obj *t, const uint32_t *d, uint64_t *i, obj **o) { return mktex(1, d[0], 1, 1, d[1], d[2], d[3], 1, d[4], d[5], d[6], d[7], i, o); }
M(ID3D11Device, CreateTexture3D, uint32_t, obj *t, const uint32_t *d, uint64_t *i, obj **o) { return mktex(3, d[0], d[1], d[2], d[3], 1, d[4], 1, d[5], d[6], d[7], d[8], i, o); }
static obj *view(int kind, const char *iface, obj *r) { obj *o = mk(kind, iface, "ID3D11DeviceChild ID3D11View"); o->res = r; c_addref(r); return o; }
static id<MTLTexture> tview(obj *r, uint32_t fmt, MTLTextureType ty, uint32_t m, uint32_t nm, uint32_t s, uint32_t ns) {
    /* UINT_MAX means all remaining levels or array slices in a D3D view. */
    if (m >= r->mips || s >= r->arr) return nil;
    if (nm == ~0u) nm = r->mips - m;
    if (ns == ~0u) ns = r->arr - s;
    if (!nm || nm > r->mips - m || !ns || ns > r->arr - s) return nil;
    MTLPixelFormat pf = r->bind & 0x40 ? r->tex.pixelFormat : fi(fmt, 0).pf; if (pf == MTLPixelFormatInvalid) pf = r->tex.pixelFormat;
    if (r->bind & 0x40 && (fmt == 47 || fmt == 22)) pf = MTLPixelFormatX32_Stencil8;
    if (pf == r->tex.pixelFormat && ty == r->tex.textureType && !m && nm == r->mips && !s && ns == r->arr) return [r->tex retain];
    if (r->skip) { uint32_t e = m + nm > r->skip ? m + nm - r->skip : 1; m = m > r->skip ? m - r->skip : 0; nm = e - m; }
    return [r->tex newTextureViewWithPixelFormat:pf textureType:ty levels:NSMakeRange(m, nm) slices:NSMakeRange(s, ns)]; }
M(ID3D11Device, CreateShaderResourceView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) { POOL;
    if (!out) return 1; obj *o = view(K_SRV, "ID3D11ShaderResourceView", r); uint32_t dim = d ? d[1] : 0, f = d && d[0] ? d[0] : r->fmt; o->vfmt = f; if (d) memcpy(o->desc, d, 24); else defdesc(o, r, f, 1);
    if (r->kind == K_BUF) { o->first = d ? d[2] : 0; o->num = d ? d[3] : r->size / (r->stride ? r->stride : 4); o->vdim = 1;
        if (f && !(r->misc & 0x60)) { fmtinfo q = fi(f, 0); MTLTextureDescriptor *td = [MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:q.pf width:o->num resourceOptions:MTLResourceStorageModeShared usage:MTLTextureUsageShaderRead]; o->tex = [r->buf newTextureWithDescriptor:td offset:(NSUInteger)o->first * q.bpp bytesPerRow:((NSUInteger)o->num * q.bpp + 255) & ~255ul]; }
        *out = o; return 0; }
    uint32_t m = 0, nm = r->mips, s = 0, ns = r->arr; MTLTextureType ty = r->tex.textureType;
    if (d) { m = d[2]; nm = d[3]; switch (dim) { case 2: case 4: ty = MTLTextureType2D; ns = 1; break; case 3: case 5: ty = MTLTextureType2DArray; s = d[4]; ns = d[5]; break; case 6: m = 0; nm = 1; break; case 7: m = 0; nm = 1; s = d[2]; ns = d[3]; break; case 8: ty = MTLTextureType3D; ns = 1; break; case 9: ty = MTLTextureTypeCube; ns = 6; break; case 10: ty = MTLTextureTypeCubeArray; s = d[4]; ns = d[5] == ~0u ? ~0u : d[5] * 6; break; } }
    if (nm == ~0u) nm = r->mips - m; if (ns == ~0u) ns = r->arr - s; o->vmip = m; o->vdim = dim; o->tex = tview(r, f, ty, m, nm, s, ns); if (!o->tex) return E_FAIL; *out = o; return 0; }
M(ID3D11Device, CreateUnorderedAccessView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) { POOL;
    if (!out) return 1; obj *o = view(K_UAV, "ID3D11UnorderedAccessView", r); uint32_t f = d && d[0] ? d[0] : r->fmt; o->vfmt = f; if (d) memcpy(o->desc, d, 20); else defdesc(o, r, f, 0);
    if (r->kind == K_BUF) { o->first = d ? d[2] : 0; o->num = d ? d[3] : r->size / (r->stride ? r->stride : 4); if (f && !(r->misc & 0x60)) { fmtinfo q = fi(f, 0); MTLTextureDescriptor *td = [MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:q.pf width:o->num resourceOptions:MTLResourceStorageModeShared usage:MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite]; o->tex = [r->buf newTextureWithDescriptor:td offset:(NSUInteger)o->first * q.bpp bytesPerRow:((NSUInteger)o->num * q.bpp + 255) & ~255ul]; } *out = o; return 0; }
    uint32_t m = d ? d[2] : 0, s = 0, ns = r->arr; MTLTextureType ty = r->tex.textureType; if (d && d[1] == 4) { ty = MTLTextureType2D; ns = 1; } if (d && d[1] == 5) { ty = MTLTextureType2DArray; s = d[3]; ns = d[4]; } o->vmip = m; o->tex = tview(r, f, ty, m, 1, s, ns); *out = o; return o->tex ? 0 : E_FAIL; }
M(ID3D11Device, CreateRenderTargetView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) { POOL;
    if (!out) return 1; obj *o = view(K_RTV, "ID3D11RenderTargetView", r); o->vfmt = d && d[0] ? d[0] : r->fmt; o->vcount = r->arr; if (d) memcpy(o->desc, d, 20); else defdesc(o, r, o->vfmt, 0);
    if (d) { uint32_t dim = d[1]; if (dim == 4 || dim == 2) { o->vmip = d[2]; o->vcount = 1; } if (dim == 5 || dim == 3) { o->vmip = d[2]; o->vslice = d[3]; o->vcount = d[4]; } if (dim == 7) { o->vslice = d[2]; o->vcount = d[3]; } if (dim == 8) { o->vmip = d[2]; o->vslice = d[3]; o->vcount = d[4]; } }
    if (r->dim == 3 && (!d || o->vcount == ~0u)) o->vcount = mipd(r->d, o->vmip) - o->vslice; if (o->vcount == ~0u) o->vcount = r->arr - o->vslice; o->tex = tview(r, o->vfmt, r->tex.textureType, 0, r->mips, 0, r->arr); *out = o; return o->tex ? 0 : E_FAIL; }
M(ID3D11Device, CreateDepthStencilView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) { POOL;
    if (!out) return 1; obj *o = view(K_DSV, "ID3D11DepthStencilView", r); o->vfmt = d && d[0] ? d[0] : r->fmt; o->vcount = 1; if (d) { if (d[1] == 3) o->vmip = d[3]; if (d[1] == 4) { o->vmip = d[3]; o->vslice = d[4]; o->vcount = d[5]; } if (d[1] == 6) { o->vslice = d[3]; o->vcount = d[4]; } } o->tex = [r->tex retain]; *out = o; return 0; }
/* ---- shaders: found by the hash of their bytecode */
static uint64_t fnv(const uint8_t *p, uint64_t n) { uint64_t h = 0xcbf29ce484222325ull; while (n--) { h ^= *p++; h *= 0x100000001b3ull; } return h; }
/* A shader the app's library lacks is made the first time the program creates it: its bytecode goes to the learn
   folder beside the app, the converter's shader tool (Contents/Helpers/dxshader, left in the app by the converter)
   rewrites it to Metal source, and the system compiles that. The program holds no shader rewriter. */
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
extern char **environ;
/* the helper runs once for the whole session (dxone.py --serve): one request line out, one answer line back */
static pthread_mutex_t g_helper_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_helper_in, *g_helper_out; static int g_helper_dead;
static int helper_ask(const char *tool, const char *src, const char *base, const char *gs) {
    pthread_mutex_lock(&g_helper_lock);
    if (!g_helper_in && !g_helper_dead) {
        int to[2], from[2]; posix_spawn_file_actions_t fa; pid_t pid;
        if (pipe(to) || pipe(from)) { g_helper_dead = 1; pthread_mutex_unlock(&g_helper_lock); return 0; }
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, to[0], 0); posix_spawn_file_actions_adddup2(&fa, from[1], 1);
        posix_spawn_file_actions_addclose(&fa, to[1]); posix_spawn_file_actions_addclose(&fa, from[0]);
        char *argv[] = {(char *)tool, "--serve", 0};
        int e = posix_spawn(&pid, tool, &fa, 0, argv, environ); posix_spawn_file_actions_destroy(&fa);
        close(to[0]); close(from[1]);
        if (e) { close(to[1]); close(from[0]); g_helper_dead = 1; }
        else { g_helper_in = fdopen(to[1], "w"); g_helper_out = fdopen(from[0], "r"); signal(SIGPIPE, SIG_IGN); }
    }
    int ok = 0; char ans[512];
    if (g_helper_in && fprintf(g_helper_in, "%s\t%s%s%s\n", src, base, gs ? "\t" : "", gs ? gs : "") > 0 && !fflush(g_helper_in)
            && fgets(ans, sizeof ans, g_helper_out)) {
        ok = !strncmp(ans, "ok", 2);
        if (!ok) fprintf(stderr, "d3d11: shader helper: %s", ans);
    } else if (g_helper_in) {             /* the helper ended: say so once and make no more shaders */
        fprintf(stderr, "d3d11: the shader helper stopped\n"); fclose(g_helper_in); fclose(g_helper_out); g_helper_in = 0; g_helper_dead = 1;
    }
    pthread_mutex_unlock(&g_helper_lock); return ok;
}
static void made_shader(const char *name, const void *code, uint64_t n, const void *gs, uint64_t gn, const char *gsname, id<MTLFunction> *fn, id *bi) {
    const char *dir = getenv("W64_LEARN_DIR"); if (!dir) return;
    NSString *tool = [[NSBundle mainBundle].bundlePath stringByAppendingPathComponent:@"Contents/Helpers/dxshader"]; if (access(tool.fileSystemRepresentation, X_OK)) return;
    char base[1100], p[1200], g[1200] = ""; snprintf(base, sizeof base, "%s/%s", dir, name);
    snprintf(p, sizeof p, "%s.json", base);
    if (access(p, R_OK)) {
        snprintf(p, sizeof p, "%s.dxbc", base); if (access(p, R_OK)) { FILE *f = fopen(p, "wb"); if (!f) return; fwrite(code, 1, n, f); fclose(f); }
        if (gs) { snprintf(g, sizeof g, "%s/%s.dxbc", dir, gsname); if (access(g, R_OK)) { FILE *f = fopen(g, "wb"); if (!f) return; fwrite(gs, 1, gn, f); fclose(f); } }
        if (!helper_ask(tool.fileSystemRepresentation, p, base, gs ? g : 0)) return;
    }
    NSData *j = [NSData dataWithContentsOfFile:[NSString stringWithFormat:@"%s.json", base]]; if (!j) return;
    *bi = [[NSJSONSerialization JSONObjectWithData:j options:0 error:nil] retain];
    NSString *src = [NSString stringWithContentsOfFile:[NSString stringWithFormat:@"%s.metal", base] encoding:NSUTF8StringEncoding error:nil]; if (!src) return;
    MTLCompileOptions *o = [[MTLCompileOptions new] autorelease]; o.fastMathEnabled = NO; NSError *e = nil;
    if (strncmp(name, "vs_", 3)) if (@available(macOS 15.0, iOS 18.0, *)) { o.mathMode = MTLMathModeRelaxed; o.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsFast; }   /* as in tools/build_dx11lib.py */
    id<MTLLibrary> l = [g_dev newLibraryWithSource:src options:o error:&e]; *fn = [l newFunctionWithName:[NSString stringWithUTF8String:name]]; [l release];
    if (!*fn) fprintf(stderr, "d3d11: shader source %s did not compile: %s\n", name, e.localizedDescription.UTF8String ?: "no such function");
}
/* A program may create thousands of shaders it never draws with, so one the library lacks is made only when it is
   first bound for drawing. */
static void need(obj *o) {
    if (!o || !o->lazy) return; o->lazy = 0;
    made_shader(o->name, o->code, o->ncode, 0, 0, 0, &o->fn, &o->bi);
    if (!o->fn && !o->bi) { fprintf(stderr, "d3d11: MISSING SHADER %s\n", o->name); return; }
    if (o->fn && !strncmp(o->name, "cs_", 3)) { NSError *e = nil; o->cps = [g_dev newComputePipelineStateWithFunction:o->fn error:&e]; if (!o->cps) fprintf(stderr, "d3d11: %s: %s\n", o->name, e.localizedDescription.UTF8String); }
}
static uint32_t mkshader(const char *k, const char *iface, const void *code, uint64_t n, obj **out) { POOL;
    if (!out) return 1; obj *o = mk(K_SH, iface, "ID3D11DeviceChild"); snprintf(o->name, 40, "%s_%016llx", k, fnv(code, n)); NSString *s = [NSString stringWithUTF8String:o->name];
    o->code = memcpy(malloc(n), code, n); o->ncode = n; o->fn = [g_lib newFunctionWithName:s]; o->bi = [g_bind[s] retain];
    if (!o->fn && !o->bi) { o->lazy = 1; *out = o; return 0; }   /* not in the library: made when first bound (need) */
    if (!o->fn && !o->bi) { fprintf(stderr, "d3d11: MISSING SHADER %s\n", o->name); const char *dir = getenv("W64_LEARN_DIR"); if (dir) { char p[1024]; snprintf(p, 1024, "%s/%s.dxbc", dir, o->name); FILE *f = fopen(p, "wb"); if (f) { fwrite(code, 1, n, f); fclose(f); } } }
    else if (o->fn && !strcmp(k, "cs")) { NSError *e = nil; o->cps = [g_dev newComputePipelineStateWithFunction:o->fn error:&e]; if (!o->cps) fprintf(stderr, "d3d11: %s: %s\n", o->name, e.localizedDescription.UTF8String); }
    *out = o; return 0; }
static MTLCompareFunction cmpf(uint32_t f) { return f ? (MTLCompareFunction)(f - 1) : MTLCompareFunctionAlways; }
static MTLStencilOperation sop(uint32_t o) { static const MTLStencilOperation t[] = {0, MTLStencilOperationKeep, MTLStencilOperationZero, MTLStencilOperationReplace, MTLStencilOperationIncrementClamp, MTLStencilOperationDecrementClamp, MTLStencilOperationInvert, MTLStencilOperationIncrementWrap, MTLStencilOperationDecrementWrap}; return t[o & 15]; }
static id<MTLDepthStencilState> mkds(const uint32_t *d) {
    MTLDepthStencilDescriptor *p = [[MTLDepthStencilDescriptor new] autorelease]; p.depthCompareFunction = d[0] ? cmpf(d[2]) : MTLCompareFunctionAlways; p.depthWriteEnabled = d[0] && d[1];
    if (d[3]) for (int b = 0; b < 2; b++) { const uint32_t *q = d + 5 + 4 * b; MTLStencilDescriptor *s = [[MTLStencilDescriptor new] autorelease]; s.readMask = d[4] & 255; s.writeMask = d[4] >> 8 & 255; s.stencilFailureOperation = sop(q[0]); s.depthFailureOperation = sop(q[1]); s.depthStencilPassOperation = sop(q[2]); s.stencilCompareFunction = cmpf(q[3]); if (b) p.backFaceStencil = s; else p.frontFaceStencil = s; }
    return [g_dev newDepthStencilStateWithDescriptor:p]; }
M(ID3D11Device, CreateDepthStencilState, uint32_t, obj *t, const uint32_t *d, obj **o) { POOL; uint32_t r = mkstate(K_DS, "ID3D11DepthStencilState", d, 52, o); if (!r) (*o)->dss = mkds(d); return r; }
M(ID3D11Device, CreateSamplerState, uint32_t, obj *t, const uint32_t *d, obj **out) { POOL;
    uint32_t r = mkstate(K_SAMP, "ID3D11SamplerState", d, 52, out); if (r) return r; const float *f = (void *)d; MTLSamplerDescriptor *s = [[MTLSamplerDescriptor new] autorelease];
    s.mipFilter = d[0] & 1 ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest; s.magFilter = d[0] & 4 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest; s.minFilter = d[0] & 0x10 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest; if (d[0] & 0x40) s.maxAnisotropy = d[5] ? d[5] : 1;
    static const MTLSamplerAddressMode a[] = {0, MTLSamplerAddressModeRepeat, MTLSamplerAddressModeMirrorRepeat, MTLSamplerAddressModeClampToEdge, MTLSamplerAddressModeClampToBorderColor, MTLSamplerAddressModeMirrorClampToEdge}; s.sAddressMode = a[d[1] & 7]; s.tAddressMode = a[d[2] & 7]; s.rAddressMode = a[d[3] & 7];
    if (d[0] & 0x80) s.compareFunction = cmpf(d[6]); s.borderColor = f[10] > .5f ? (f[7] > .5f ? MTLSamplerBorderColorOpaqueWhite : MTLSamplerBorderColorOpaqueBlack) : MTLSamplerBorderColorTransparentBlack; s.lodMinClamp = f[11] > 0 ? f[11] : 0; s.lodMaxClamp = f[12] > s.lodMinClamp ? f[12] : s.lodMinClamp; (*out)->ss = [g_dev newSamplerStateWithDescriptor:s]; return 0; }
M(ID3D11Device, CheckFormatSupport, uint32_t, obj *t, uint32_t f, uint32_t *o) { fmtinfo q = fi(f, 0); int vx = vf(f) != MTLVertexFormatInvalid; if (q.pf == MTLPixelFormatInvalid && !vx) { *o = 0; return E_FAIL; } int dep = f == 20 || f == 40 || f == 45 || f == 55; *o = (vx ? 2 : 0) | (q.pf ? 0x70 | 0x100 | 0x200 | 0x400 | 0x800 : 0) | (dep ? 0x10000 : q.blk == 1 && q.pf ? 0x4000 | 0x8000 | 0x200000 | 0x400000 | 0x1000 : 0) | (f == 57 || f == 42 ? 4 : 0) | 0x800000;
    /* Typed UAVs for single-channel, RGBA16 float and RGBA8 unorm textures
       backed by shader-writable Metal formats. */
    switch (f) {
    case 10: case 28: case 41: case 42: case 43: case 54: case 61:
        *o |= 0x02000000u; break;
    }
    return 0; }
M(ID3D11Device, CheckMultisampleQualityLevels, uint32_t, obj *t, uint32_t f, uint32_t n, uint32_t *o) { *o = n && [g_dev supportsTextureSampleCount:n] && fi(f, 0).pf ? 1 : 0; return 0; }
X(Flush, void, int x) { POOL; flush(0); }
M(ID3D11DeviceContext, ClearState, void, obj *t) { end_enc(); memset(&C, 0, sizeof C); C.smask = ~0u; g_gs = g_hs = g_ds = 0; }
static void attach(MTLRenderPassAttachmentDescriptor *a, obj *v) { a.texture = v->tex; a.level = v->vmip; if (v->res->dim == 3) a.depthPlane = v->vslice; else a.slice = v->vslice; a.loadAction = MTLLoadActionLoad; a.storeAction = MTLStoreActionStore; }
static int has_stencil(obj *v) { return v->res->tex.pixelFormat == MTLPixelFormatDepth32Float_Stencil8; }
/* A clear waits for the pass that draws next and becomes its load action. A pass of its own would store the whole target only for the
   next to load it again, which is what a tile-based GPU is slowest at. Whatever else comes first (cb) gets the clears as they were. */
static struct { MTLRenderPassDescriptor *p; id<MTLTexture> of; int depth; } clr[16];
static void clears(void) { int n = nclr; nclr = 0; for (int i = 0; i < n; i++) { MTLRenderPassDescriptor *p = clr[i].p; [[cb() renderCommandEncoderWithDescriptor:p] endEncoding]; [p release]; } }
static void clear_later(MTLRenderPassDescriptor *p, obj *v, int depth) { if (nclr == 16) clears(); clr[nclr].p = [p retain]; clr[nclr].of = v->res->tex; clr[nclr++].depth = depth; }
static MTLRenderPassAttachmentDescriptor *clr_at(int i) { return clr[i].depth ? (id)clr[i].p.depthAttachment : (id)clr[i].p.colorAttachments[0]; }
static int same_image(MTLRenderPassAttachmentDescriptor *a, MTLRenderPassAttachmentDescriptor *b) { return a.texture == b.texture && a.level == b.level && a.slice == b.slice && a.depthPlane == b.depthPlane; }
static void clears_into(MTLRenderPassDescriptor *p) {
    MTLRenderPassAttachmentDescriptor *at[9]; int n = 0; if (p.renderTargetArrayLength) return; for (int i = 0; i < 8; i++) if (C.rtv[i]) at[n++] = p.colorAttachments[i]; if (C.dsv) at[n++] = p.depthAttachment;
    for (int i = 1; i < n; i++) if (mipd((uint32_t)at[i].texture.width, (uint32_t)at[i].level) != mipd((uint32_t)at[0].texture.width, (uint32_t)at[0].level) || mipd((uint32_t)at[i].texture.height, (uint32_t)at[i].level) != mipd((uint32_t)at[0].texture.height, (uint32_t)at[0].level)) return;   /* a pass covers what all its targets share */
    for (int i = 0; i < nclr; i++) for (int j = 0; j < 9; j++) { obj *v = j < 8 ? C.rtv[j] : C.dsv; if (v && v->res->tex == clr[i].of && (j == 8) == clr[i].depth && clr_at(i).texture != v->tex) return; }   /* the same image seen through another view */
    int left = 0; for (int i = 0; i < nclr; i++) { MTLRenderPassDescriptor *c = clr[i].p; int hit = 0;
        if (!clr[i].depth) for (int j = 0; j < 8; j++) { if (C.rtv[j] && same_image(p.colorAttachments[j], c.colorAttachments[0])) { p.colorAttachments[j].loadAction = MTLLoadActionClear; p.colorAttachments[j].clearColor = c.colorAttachments[0].clearColor; hit = 1; } }
        else if (C.dsv && same_image(p.depthAttachment, c.depthAttachment)) { hit = 1; if (c.depthAttachment.loadAction == MTLLoadActionClear) { p.depthAttachment.loadAction = MTLLoadActionClear; p.depthAttachment.clearDepth = c.depthAttachment.clearDepth; } if (c.stencilAttachment.texture && c.stencilAttachment.loadAction == MTLLoadActionClear) { p.stencilAttachment.loadAction = MTLLoadActionClear; p.stencilAttachment.clearStencil = c.stencilAttachment.clearStencil; } }
        if (hit) [c release]; else clr[left++] = clr[i]; }
    nclr = left; }
X(ClearRenderTargetView, void, obj *v, const float *c) { POOL; end_enc(); for (uint32_t k = 0; k < (v->vcount ? v->vcount : 1); k++) { MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; attach(p.colorAttachments[0], v); if (k) { if (v->res->dim == 3) p.colorAttachments[0].depthPlane = v->vslice + k; else p.colorAttachments[0].slice = v->vslice + k; } p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].clearColor = MTLClearColorMake(c[0], c[1], c[2], c[3]); clear_later(p, v, 0); } }
X(ClearDepthStencilView, void, obj *v, uint32_t f, float d, uint8_t s) { POOL; end_enc(); for (uint32_t k = 0; k < (v->vcount ? v->vcount : 1); k++) { MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; attach(p.depthAttachment, v); p.depthAttachment.slice = v->vslice + k; if (f & 1) { p.depthAttachment.loadAction = MTLLoadActionClear; p.depthAttachment.clearDepth = d; } if (has_stencil(v)) { attach(p.stencilAttachment, v); p.stencilAttachment.slice = v->vslice + k; if (f & 2) { p.stencilAttachment.loadAction = MTLLoadActionClear; p.stencilAttachment.clearStencil = s; } } clear_later(p, v, 1); } }
static void qmark(void) { if (C.q && g_re) { if (C.q->nq < 16) { uint32_t o = (g_visn++ % 8192) * 8; C.q->qoff[C.q->nq++] = o; [g_re setVisibilityResultMode:MTLVisibilityResultModeCounting offset:o]; } } }
/* What the open encoder was last given. Setting the same thing again costs as much as the first time, and most draws change little.
   An encoder keeps what it is given alive, so the same pointer is the same object. */
static struct { id buf[3][31], tex[3][128], smp[3][16], pso, dss; NSUInteger off[3][31]; uint32_t lens[3][31], rs[10], sref, nvp; int lensat[3], state; float bf[4]; MTLViewport vp[16]; MTLScissorRect sc; } E;
static id<MTLRenderCommandEncoder> renc(void) {
    if (g_re) return g_re; if (g_ce) end_enc(); memset(&E, 0, sizeof E); MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; int any = 0;
    for (int i = 0; i < 8; i++) if (C.rtv[i]) { attach(p.colorAttachments[i], C.rtv[i]); any = 1; if (C.rtv[i]->vcount > 1) p.renderTargetArrayLength = C.rtv[i]->vcount; }
    if (C.dsv) { attach(p.depthAttachment, C.dsv); if (has_stencil(C.dsv)) attach(p.stencilAttachment, C.dsv); any = 1; if (C.dsv->vcount > 1) p.renderTargetArrayLength = C.dsv->vcount; }
    if (!any) return nil; if (nclr) clears_into(p); p.visibilityResultBuffer = g_vis; if (timing) passes++; g_re = [[cb() renderCommandEncoderWithDescriptor:p] retain]; qmark(); return g_re; }
static MTLBlendFactor bfac(uint32_t b, int al) { switch (b) { case 1: return 0; case 2: return MTLBlendFactorOne; case 3: return MTLBlendFactorSourceColor; case 4: return MTLBlendFactorOneMinusSourceColor; case 5: return MTLBlendFactorSourceAlpha; case 6: return MTLBlendFactorOneMinusSourceAlpha; case 7: return MTLBlendFactorDestinationAlpha; case 8: return MTLBlendFactorOneMinusDestinationAlpha; case 9: return MTLBlendFactorDestinationColor; case 10: return MTLBlendFactorOneMinusDestinationColor; case 11: return MTLBlendFactorSourceAlphaSaturated; case 14: return al ? MTLBlendFactorBlendAlpha : MTLBlendFactorBlendColor; case 15: return al ? MTLBlendFactorOneMinusBlendAlpha : MTLBlendFactorOneMinusBlendColor; case 16: return MTLBlendFactorSource1Color; case 17: return MTLBlendFactorOneMinusSource1Color; case 18: return MTLBlendFactorSource1Alpha; case 19: return MTLBlendFactorOneMinusSource1Alpha; } return MTLBlendFactorOne; }
static id<MTLRenderPipelineState> pso(void) {
    static struct { obj *vs, *ps, *il; uint32_t st[16], f[9], smp, tc; uint32_t bl[66]; } k; k.vs = C.s[VS].sh; k.ps = C.s[PS].sh; k.il = C.il; for (int i = 0; i < 16; i++) k.st[i] = C.vb[i] ? C.vbs[i] : 0;
    if (!g_keyed) { g_keyed = 1; memset(k.f, 0, sizeof k.f); k.smp = 1; for (int i = 0; i < 8; i++) if (C.rtv[i]) { k.f[i] = (uint32_t)C.rtv[i]->tex.pixelFormat; k.smp = (uint32_t)C.rtv[i]->tex.sampleCount; } if (C.dsv) { k.f[8] = (uint32_t)C.dsv->tex.pixelFormat; k.smp = (uint32_t)C.dsv->tex.sampleCount; } }
    if (C.blend) memcpy(k.bl, C.blend->st, 264); else memset(k.bl, 0, 264); k.tc = C.topo == 1 ? 1 : C.topo <= 3 ? 2 : 3;
    static typeof(k) was; static id wasp; if (wasp && !memcmp(&was, &k, sizeof k)) return wasp == [NSNull null] ? nil : wasp;   /* most draws use the pipeline of the one before (g_pso keeps it) */
    NSData *kd = [NSData dataWithBytes:&k length:sizeof k]; id p = g_pso[kd]; if (p) { was = k; wasp = p; return p == [NSNull null] ? nil : p; }
    MTLRenderPipelineDescriptor *d = [[MTLRenderPipelineDescriptor new] autorelease]; d.vertexFunction = k.vs->fn; d.fragmentFunction = k.ps ? k.ps->fn : nil; d.rasterSampleCount = k.smp; d.inputPrimitiveTopology = (MTLPrimitiveTopologyClass)k.tc;
    MTLVertexDescriptor *v = [MTLVertexDescriptor vertexDescriptor]; uint32_t ub = 0; NSArray *at = k.vs->bi[@"attr"];
    for (NSArray *a in at) { int ok = 0; for (int i = 0; k.il && i < k.il->nel; i++) if (!strcasecmp(k.il->el[i].sem, [a[0] UTF8String]) && k.il->el[i].idx == [a[1] unsignedIntValue]) { uint32_t s = k.il->el[i].slot, r = [a[2] unsignedIntValue]; v.attributes[r].format = vf(k.il->el[i].fmt); v.attributes[r].offset = k.il->el[i].off; v.attributes[r].bufferIndex = 30 - s; ok = 1;
            if (!(ub >> s & 1)) { ub |= 1u << s; MTLVertexBufferLayoutDescriptor *l = v.layouts[30 - s]; uint32_t st = k.st[s]; l.stride = st ? st : 256; l.stepFunction = !st ? MTLVertexStepFunctionConstant : k.il->el[i].cls ? MTLVertexStepFunctionPerInstance : MTLVertexStepFunctionPerVertex; l.stepRate = !st ? 0 : k.il->el[i].cls ? k.il->el[i].step : 1; if (st && k.il->el[i].cls && !k.il->el[i].step) { l.stepFunction = MTLVertexStepFunctionConstant; l.stepRate = 0; } } break; }
        if (!ok) fprintf(stderr, "d3d11: %s reads %s%d, not in the input layout\n", k.vs->name, [a[0] UTF8String], [a[1] intValue]); }
    if (ub) d.vertexDescriptor = v;
    for (int i = 0; i < 8; i++) if (k.f[i]) { MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[i]; c.pixelFormat = (MTLPixelFormat)k.f[i]; if (C.blend) { const uint32_t *b = k.bl + 2 + 8 * (k.bl[1] ? i : 0); uint32_t m = b[7] & 15; c.writeMask = (m & 1 ? MTLColorWriteMaskRed : 0) | (m & 2 ? MTLColorWriteMaskGreen : 0) | (m & 4 ? MTLColorWriteMaskBlue : 0) | (m & 8 ? MTLColorWriteMaskAlpha : 0); if (b[0]) { c.blendingEnabled = YES; c.sourceRGBBlendFactor = bfac(b[1], 0); c.destinationRGBBlendFactor = bfac(b[2], 0); c.rgbBlendOperation = (MTLBlendOperation)(b[3] - 1); c.sourceAlphaBlendFactor = bfac(b[4], 1); c.destinationAlphaBlendFactor = bfac(b[5], 1); c.alphaBlendOperation = (MTLBlendOperation)(b[6] - 1); } } }
    if (C.blend) d.alphaToCoverageEnabled = k.bl[0] != 0; if (k.f[8]) { d.depthAttachmentPixelFormat = (MTLPixelFormat)k.f[8]; if (k.f[8] == MTLPixelFormatDepth32Float_Stencil8) d.stencilAttachmentPixelFormat = (MTLPixelFormat)k.f[8]; }
    NSError *e = nil; p = [g_dev newRenderPipelineStateWithDescriptor:d error:&e]; if (!p) { fprintf(stderr, "d3d11: pipeline %s + %s: %s\n", k.vs->name, k.ps ? k.ps->name : "-", e.localizedDescription.UTF8String);
        static int nlog; if (nlog++ < 12) { MTLVertexDescriptor *vd = d.vertexDescriptor; for (int i = 0; i < 31; i++) { MTLVertexAttributeDescriptor *a = vd.attributes[i]; if (a.format == MTLVertexFormatInvalid) continue;
            MTLVertexBufferLayoutDescriptor *l = vd.layouts[a.bufferIndex]; fprintf(stderr, "d3d11:   attr %d fmt %lu off %lu buf %lu stride %lu step %lu/%lu\n", i, (unsigned long)a.format, (unsigned long)a.offset, (unsigned long)a.bufferIndex, (unsigned long)l.stride, (unsigned long)l.stepFunction, (unsigned long)l.stepRate); }
            for (int i = 0; i < 8; i++) { MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[i]; if (c.pixelFormat) fprintf(stderr, "d3d11:   color %d fmt %lu blend %d\n", i, (unsigned long)c.pixelFormat, (int)c.blendingEnabled); }
            fprintf(stderr, "d3d11:   depth %lu stencil %lu samples %lu\n", (unsigned long)d.depthAttachmentPixelFormat, (unsigned long)d.stencilAttachmentPixelFormat, (unsigned long)d.rasterSampleCount); } } g_pso[kd] = p ? p : [NSNull null]; [p release]; return p; }
static struct binds *binds(obj *o) {
    if (o->tab) return o->tab; struct binds *t = calloc(1, sizeof *t); NSDictionary *b = o->bi; static NSString *const names[4] = {@"cb", @"srv", @"uav", @"samp"};
    for (int k = 0; k < 4; k++) { NSArray *l = b[names[k]]; t->of[k] = calloc(l.count + 1, sizeof(bnd)); for (NSArray *a in l) { bnd *q = &t->of[k][t->n[k]++]; q->slot = [a[0] intValue]; q->at = [a[1] intValue]; if (k == 1 || k == 2) { q->tex = [a[2] isEqual:@"tex"]; if (!q->tex) q->unit = [a[3] intValue] ?: 4; } } }
    t->lens = [b[@"lens"] intValue]; for (NSNumber *n in b[@"tgsm"]) if (t->ntg < 16) t->tg[t->ntg++] = ([n unsignedIntValue] + 15) & ~15u; NSArray *g = b[@"threads"]; if (g.count == 3) t->threads = MTLSizeMake([g[0] intValue], [g[1] intValue], [g[2] intValue]);
    return o->tab = t; }
#define ON(s, vertex, fragment, compute) do { if (s == VS) [enc vertex]; else if (s == PS) [enc fragment]; else [enc compute]; } while (0)
static void usebuf(int s, id enc, id<MTLBuffer> b, NSUInteger off, int ix) {
    if (E.buf[s][ix] == b && b) { if (E.off[s][ix] == off) return; E.off[s][ix] = off; ON(s, setVertexBufferOffset:off atIndex:ix, setFragmentBufferOffset:off atIndex:ix, setBufferOffset:off atIndex:ix); return; }
    E.buf[s][ix] = b; E.off[s][ix] = off; if (E.lensat[s] == ix + 1) E.lensat[s] = 0; ON(s, setVertexBuffer:b offset:off atIndex:ix, setFragmentBuffer:b offset:off atIndex:ix, setBuffer:b offset:off atIndex:ix); }
static void usetex(int s, id enc, id<MTLTexture> t, int ix) { if (E.tex[s][ix] == t) return; E.tex[s][ix] = t; ON(s, setVertexTexture:t atIndex:ix, setFragmentTexture:t atIndex:ix, setTexture:t atIndex:ix); }
static void bindstage(int s, id enc) {
    stage *g = &C.s[s]; if (!g->sh) return; struct binds *t = binds(g->sh); uint32_t lens[31] = {0};
    static id<MTLBuffer> zero; if (!zero) zero = [g_dev newBufferWithLength:65536 options:MTLResourceStorageModeShared];
    for (bnd *q = t->of[0], *z = q + t->n[0]; q < z; q++) { obj *o = g->cb[q->slot]; usebuf(s, enc, o ? o->buf : zero, o ? (NSUInteger)g->cbo[q->slot] * 16 : 0, q->at); }   /* SetConstantBuffers1 offsets count 16-byte constants */
    for (int k = 1; k < 3; k++) for (bnd *q = t->of[k], *z = q + t->n[k]; q < z; q++) { obj *o = k == 1 ? g->srv[q->slot] : (s == CS ? C.uav : C.ouav)[q->slot];
        if (q->tex) usetex(s, enc, o ? o->tex : nil, q->at); else if (o) { usebuf(s, enc, o->res->buf, (NSUInteger)o->first * q->unit, q->at); lens[q->at] = o->num * q->unit; } }
    for (bnd *q = t->of[3], *z = q + t->n[3]; q < z; q++) { obj *o = g->samp[q->slot]; id<MTLSamplerState> ss = o ? o->ss : g_defsamp; int ix = q->at; if (E.smp[s][ix] == ss && ss) continue; E.smp[s][ix] = ss; ON(s, setVertexSamplerState:ss atIndex:ix, setFragmentSamplerState:ss atIndex:ix, setSamplerState:ss atIndex:ix); }
    int li = t->lens; if (li >= 0 && (E.lensat[s] != li + 1 || memcmp(lens, E.lens[s], sizeof lens))) { memcpy(E.lens[s], lens, sizeof lens); E.lensat[s] = li + 1; E.buf[s][li] = nil; ON(s, setVertexBytes:lens length:sizeof lens atIndex:li, setFragmentBytes:lens length:sizeof lens atIndex:li, setBytes:lens length:sizeof lens atIndex:li); } }
/* a geometry shader that only passes vertices on and picks the slice is built into a second form of each vertex shader it fits */
static obj *slice_vs(obj *vs, obj *gs) { for (int i = 0; i < 8; i++) if (vs->vgs[i] == gs) return vs->var[i]; NSString *s = [NSString stringWithFormat:@"%s__%s", vs->name, gs->name]; obj *o = 0; id<MTLFunction> mf = nil; id mb = nil; if (!g_bind[s] && vs->code && gs->code) made_shader(s.UTF8String, vs->code, vs->ncode, gs->code, gs->ncode, gs->name, &mf, &mb);
    if (g_bind[s] || mb) { o = mk(K_SH, "ID3D11VertexShader", "ID3D11DeviceChild"); snprintf(o->name, 64, "%s", s.UTF8String); o->fn = mf ?: [g_lib newFunctionWithName:s]; o->bi = mb ?: [g_bind[s] retain]; } else fprintf(stderr, "d3d11: no form of %s for %s\n", vs->name, gs->name); for (int i = 0; i < 8; i++) if (!vs->vgs[i]) { vs->vgs[i] = gs; vs->var[i] = o; break; } return o; }
static int predraw_(void); static int d11state(id<MTLRenderCommandEncoder> e); static int d11vb(id<MTLRenderCommandEncoder> e);
static void d11x(int indexed, uint32_t n, uint32_t ni, uint32_t first, int32_t base, uint32_t si);
static void forget(void) { E.pso = nil; memset(E.buf, 0, sizeof E.buf); memset(E.lensat, 0, sizeof E.lensat); }   /* d11x sets its own pipeline and buffers */
/* tessellation, or a geometry shader that is more than a pass-through, runs through the Direct3D 12 path (d3d12.h d11x) */
static int x11(void) { return g_hs || g_ds || (g_gs && !g_gs->bi); }
static int predraw(void) { if (timing) draws++; if (!g_gs || !g_gs->bi || g_hs || !C.s[VS].sh) return predraw_(); obj *vs = C.s[VS].sh, *gs = g_gs, *v = slice_vs(vs, gs); if (!v) return 0; C.s[VS].sh = v; g_gs = 0; int r = predraw_(); g_gs = gs; C.s[VS].sh = vs; return r; }
static int predraw_(void) {
    if (g_gs || g_hs || g_ds) { static int n; if (n++ < 5) fprintf(stderr, "d3d11: draw with a geometry or tessellation shader skipped\n"); return 0; }
    if (!C.s[VS].sh || !C.s[VS].sh->fn || (C.s[PS].sh && !C.s[PS].sh->fn) || C.topo < 1 || C.topo > 5) return 0;
    id<MTLRenderPipelineState> p = pso(); if (!p) return 0; id<MTLRenderCommandEncoder> e = renc(); if (!e) return 0; if (E.pso != p) [e setRenderPipelineState:E.pso = p]; return d11state(e) && d11vb(e); }
static int d11state(id<MTLRenderCommandEncoder> e) {
    uint32_t tw = ~0u, th = ~0u; for (int i = 0; i < 8; i++) if (C.rtv[i]) { tw = mipd(C.rtv[i]->res->w, C.rtv[i]->vmip); th = mipd(C.rtv[i]->res->h, C.rtv[i]->vmip); break; } if (tw == ~0u && C.dsv) { tw = mipd(C.dsv->res->w, C.dsv->vmip); th = mipd(C.dsv->res->h, C.dsv->vmip); }
    MTLViewport v[16]; for (uint32_t i = 0; i < C.nvp; i++) v[i] = (MTLViewport){C.vp[i][0], C.vp[i][1], C.vp[i][2], C.vp[i][3], C.vp[i][4], C.vp[i][5]}; int all = !E.state; E.state = 1;   /* a new encoder has nothing yet */
    if (C.nvp && (C.nvp != E.nvp || memcmp(v, E.vp, C.nvp * sizeof *v))) { E.nvp = C.nvp; memcpy(E.vp, v, C.nvp * sizeof *v); [e setViewports:v count:C.nvp]; }
    const uint32_t *r = C.rs ? C.rs->st : (const uint32_t[]){3, 3, 0, 0, 0, 0, 1, 0, 0, 0}; if (all || memcmp(r, E.rs, sizeof E.rs)) { memcpy(E.rs, r, sizeof E.rs); [e setTriangleFillMode:r[0] == 2 ? MTLTriangleFillModeLines : MTLTriangleFillModeFill]; [e setCullMode:r[1] == 2 ? MTLCullModeFront : r[1] == 3 ? MTLCullModeBack : MTLCullModeNone]; [e setFrontFacingWinding:r[2] ? MTLWindingCounterClockwise : MTLWindingClockwise]; float cl, sl; memcpy(&cl, r + 4, 4); memcpy(&sl, r + 5, 4); [e setDepthBias:(float)(int32_t)r[3] slopeScale:sl clamp:cl]; [e setDepthClipMode:r[6] ? MTLDepthClipModeClip : MTLDepthClipModeClamp]; }
    MTLScissorRect sc = {0, 0, tw, th}; if (r[7] && C.nsc) { int32_t *q = C.sc[0]; int32_t x0 = q[0] < 0 ? 0 : q[0], y0 = q[1] < 0 ? 0 : q[1], x1 = q[2] > (int32_t)tw ? (int32_t)tw : q[2], y1 = q[3] > (int32_t)th ? (int32_t)th : q[3]; if (x1 <= x0 || y1 <= y0) return 0; sc = (MTLScissorRect){x0, y0, x1 - x0, y1 - y0}; } if (all || memcmp(&sc, &E.sc, sizeof sc)) [e setScissorRect:E.sc = sc];
    static id<MTLDepthStencilState> dd, none; if (!dd) { dd = mkds((const uint32_t[]){1, 1, 2, 0, 0xffff, 1, 1, 1, 8, 1, 1, 1, 8}); none = mkds((const uint32_t[]){0, 0, 8, 0, 0xffff, 1, 1, 1, 8, 1, 1, 1, 8}); } id<MTLDepthStencilState> ds = !C.dsv ? none : C.ds ? C.ds->dss : dd; if (E.dss != ds) [e setDepthStencilState:E.dss = ds];
    if (all || E.sref != C.sref) [e setStencilReferenceValue:E.sref = C.sref]; if (all || memcmp(E.bf, C.bf, sizeof E.bf)) { memcpy(E.bf, C.bf, sizeof E.bf); [e setBlendColorRed:C.bf[0] green:C.bf[1] blue:C.bf[2] alpha:C.bf[3]]; }
    return 1; }
static int d11vb(id<MTLRenderCommandEncoder> e) { for (int i = 0; i < 16; i++) if (C.vb[i]) usebuf(VS, e, C.vb[i]->buf, C.vbo[i], 30 - i); bindstage(VS, e); bindstage(PS, e); return 1; }
static MTLPrimitiveType prim(void) { static const MTLPrimitiveType t[] = {0, MTLPrimitiveTypePoint, MTLPrimitiveTypeLine, MTLPrimitiveTypeLineStrip, MTLPrimitiveTypeTriangle, MTLPrimitiveTypeTriangleStrip}; return t[C.topo]; }
static void drw(uint32_t n, uint32_t inst, uint32_t first, uint32_t fi_) { POOL; if (n && inst && x11()) { d11x(0, n, inst, first, 0, fi_); forget(); return; } if (n && inst && predraw()) [g_re drawPrimitives:prim() vertexStart:first vertexCount:n instanceCount:inst baseInstance:fi_]; }
static void dri(uint32_t n, uint32_t inst, uint32_t first, int32_t bv, uint32_t fi_) { POOL; if (n && inst && x11()) { d11x(1, n, inst, first, bv, fi_); forget(); return; } if (n && inst && C.ib && predraw()) { int s = C.ibf == 57; [g_re drawIndexedPrimitives:prim() indexCount:n indexType:s ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32 indexBuffer:C.ib->buf indexBufferOffset:C.ibo + first * (s ? 2 : 4) instanceCount:inst baseVertex:bv baseInstance:fi_]; } }
X(Draw, void, uint32_t n, uint32_t f) { drw(n, 1, f, 0); }
X(DrawIndexed, void, uint32_t n, uint32_t f, int32_t b) { dri(n, 1, f, b, 0); }
X(DrawInstanced, void, uint32_t n, uint32_t i, uint32_t f, uint32_t fi_) { drw(n, i, f, fi_); }
X(DrawIndexedInstanced, void, uint32_t n, uint32_t i, uint32_t f, int32_t b, uint32_t fi_) { dri(n, i, f, b, fi_); }
X(DrawInstancedIndirect, void, obj *b, uint32_t o) { POOL; if (predraw()) [g_re drawPrimitives:prim() indirectBuffer:b->buf indirectBufferOffset:o]; }
X(DrawIndexedInstancedIndirect, void, obj *b, uint32_t o) { POOL; if (C.ib && predraw()) [g_re drawIndexedPrimitives:prim() indexType:C.ibf == 57 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32 indexBuffer:C.ib->buf indexBufferOffset:C.ibo indirectBuffer:b->buf indirectBufferOffset:o]; }
/* Dispatches that follow each other share an encoder, which runs them in order. One that reads its size from a buffer starts a new one: the buffer may
   be what the dispatch before it wrote. */
static void disp(uint32_t x, uint32_t y, uint32_t z, obj *ib, uint32_t io) { POOL; obj *s = C.s[CS].sh; if (!s || !s->cps) return; if (!g_ce || ib) { end_enc(); g_ce = [[cb() computeCommandEncoder] retain]; memset(&E, 0, sizeof E); }
    id<MTLComputeCommandEncoder> e = g_ce; struct binds *t = binds(s); if (E.pso != s->cps) { [e setComputePipelineState:E.pso = s->cps]; for (int i = 0; i < t->ntg; i++) [e setThreadgroupMemoryLength:t->tg[i] atIndex:i]; } bindstage(CS, e);
    if (ib) [e dispatchThreadgroupsWithIndirectBuffer:ib->buf indirectBufferOffset:io threadsPerThreadgroup:t->threads]; else [e dispatchThreadgroups:MTLSizeMake(x, y, z) threadsPerThreadgroup:t->threads]; }
X(Dispatch, void, uint32_t x, uint32_t y, uint32_t z) { if (x && y && z) disp(x, y, z, 0, 0); }
X(DispatchIndirect, void, obj *b, uint32_t o) { disp(0, 0, 0, b, o); }
/* A staging resource waits only for the work that wrote it. Work that still reads what the program is about to change keeps the old memory and
   the program gets a copy: waiting for all of it would make the processor and the GPU take turns, once in every frame that uploads this way. */
static uint32_t readwait(obj *r, uint32_t type, uint32_t fl) { if (r->usage != 3) { flush(1); return 0; }
    id<MTLCommandBuffer> c = r->wcb; if (c) { if (c == g_cb) flush(0); if (c.status < MTLCommandBufferStatusCompleted) { if (fl & 0x100000) return 0x887a000au; time_wait(c); } [r->wcb release]; r->wcb = nil; }
    if (type != 1 && r->ucb) { if (r->ucb.status < MTLCommandBufferStatusCompleted) { id<MTLBuffer> *b = r->kind == K_BUF ? &r->buf : &r->stg, n = [g_dev newBufferWithBytes:(*b).contents length:(*b).length options:MTLResourceStorageModeShared]; [*b release]; *b = n; } [r->ucb release]; r->ucb = nil; }
    return 0; }
X(Map, uint32_t, obj *r, uint32_t sub, uint32_t type, uint32_t fl, uint64_t *m) { POOL;
    if (timing) maps++;
    if (r->kind == K_BUF) { if (type == 4) r->buf = renewed(r->buf, r->bind); else if (type != 5) { uint32_t w = readwait(r, type, fl); if (w) return w; } m[0] = (uint64_t)r->buf.contents; m[1] = (uint64_t)r->size << 32 | r->size; return 0; }
    if (!r->stg) return E_INVALIDARG; if (type == 4) { id<MTLBuffer> n = [g_dev newBufferWithLength:r->stg.length options:MTLResourceStorageModeShared]; [r->stg release]; r->stg = n; } else if (type != 5) { uint32_t w = readwait(r, type, fl); if (w) return w; }
    uint32_t row, rows; pitch(r, sub % r->mips, &row, &rows); m[0] = (uint64_t)r->stg.contents + r->stgoff[sub]; m[1] = (uint64_t)(r->stgpitch[sub % r->mips] * rows) << 32 | r->stgpitch[sub % r->mips]; return 0; }
X(Unmap, void, obj *r, uint32_t sub) { POOL; if (r->kind == K_TEX && r->usage == 2) { uint32_t m = sub % r->mips, row, rows; pitch(r, m, &row, &rows); upload(r, sub, (uint8_t *)r->stg.contents + r->stgoff[sub], r->stgpitch[m], r->stgpitch[m] * rows, 0); } }
X(UpdateSubresource, void, obj *r, uint32_t sub, const uint32_t *box, const void *p, uint32_t rp, uint32_t dp) { POOL;
    if (r->kind == K_BUF) { uint32_t o = box ? box[0] : 0, n = box ? box[3] - box[0] : r->size; if (!o && n == r->size && r->bind == 4) { r->buf = renewed(r->buf, 4); memcpy(r->buf.contents, p, n); return; } id<MTLBuffer> s = [g_dev newBufferWithBytes:p length:n options:MTLResourceStorageModeShared]; if (!o && n == r->size) { id<MTLBuffer> f = [g_dev newBufferWithLength:r->buf.length options:MTLResourceStorageModeShared]; memcpy(f.contents, p, n); if (r->bind & ~4u) { id<MTLBlitCommandEncoder> e = blit(); [e copyFromBuffer:s sourceOffset:0 toBuffer:r->buf destinationOffset:0 size:n]; [e endEncoding]; [f release]; } else { [r->buf release]; r->buf = f; } } else { id<MTLBlitCommandEncoder> e = blit(); [e copyFromBuffer:s sourceOffset:0 toBuffer:r->buf destinationOffset:o size:n]; [e endEncoding]; } [s release]; return; }
    if (r->tex) upload(r, sub, p, rp, dp, box); }
static void copysub(obj *d, uint32_t ds, uint32_t x, uint32_t y, uint32_t z, obj *s, uint32_t ss, const uint32_t *box) {
    if (d->kind != K_BUF && ((d->tex && ds % d->mips < d->skip) || (s->tex && ss % s->mips < s->skip))) {   /* a level that is not kept */
        static int said; if (!(d->tex && ds % d->mips < d->skip) && !said++) fprintf(stderr, "d3d11: a copy from the largest level of a texture kept at half its size is left out\n"); return; }
    id<MTLBlitCommandEncoder> e = blit();
    if (d->kind == K_BUF) { uint32_t o = box ? box[0] : 0, n = box ? box[3] - box[0] : s->size; [e copyFromBuffer:s->buf sourceOffset:o toBuffer:d->buf destinationOffset:x size:n]; [e endEncoding]; return; }
    uint32_t sm = ss % s->mips, dm = ds % d->mips; fmtinfo f = fi(s->fmt, s->bind & 0x40); MTLSize sz = box ? MTLSizeMake(box[3] - box[0], box[4] - box[1], box[5] - box[2]) : MTLSizeMake(mipd(s->w, sm), mipd(s->h, sm), s->dim == 3 ? mipd(s->d, sm) : 1); MTLOrigin so = box ? MTLOriginMake(box[0], box[1], box[2]) : MTLOriginMake(0, 0, 0), dd = MTLOriginMake(x, y, z); uint32_t rows = (uint32_t)(sz.height + f.blk - 1) / f.blk, sl = sm - (s->tex ? s->skip : 0), dl = dm - (d->tex ? d->skip : 0);
    if (s->tex && d->tex) [e copyFromTexture:s->tex sourceSlice:ss / s->mips sourceLevel:sl sourceOrigin:so sourceSize:sz toTexture:d->tex destinationSlice:ds / d->mips destinationLevel:dl destinationOrigin:dd];
    else if (s->tex) [e copyFromTexture:s->tex sourceSlice:ss / s->mips sourceLevel:sl sourceOrigin:so sourceSize:sz toBuffer:d->stg destinationOffset:d->stgoff[ds] + y / f.blk * d->stgpitch[dm] + x / f.blk * f.bpp destinationBytesPerRow:d->stgpitch[dm] destinationBytesPerImage:(NSUInteger)d->stgpitch[dm] * rows options:s->bind & 0x40 && f.aspect == 3 ? MTLBlitOptionDepthFromDepthStencil : MTLBlitOptionNone];
    else if (d->tex) [e copyFromBuffer:s->stg sourceOffset:s->stgoff[ss] + so.y / f.blk * s->stgpitch[sm] + so.x / f.blk * f.bpp sourceBytesPerRow:s->stgpitch[sm] sourceBytesPerImage:(NSUInteger)s->stgpitch[sm] * rows sourceSize:sz toTexture:d->tex destinationSlice:ds / d->mips destinationLevel:dl destinationOrigin:dd];
    else for (uint32_t r = 0; r < rows; r++) [e copyFromBuffer:s->stg sourceOffset:s->stgoff[ss] + r * s->stgpitch[sm] toBuffer:d->stg destinationOffset:d->stgoff[ds] + r * d->stgpitch[dm] size:(sz.width + f.blk - 1) / f.blk * f.bpp];
    [e endEncoding]; }
static void copied(obj *d, obj *s) { if (d->usage == 3) { id<MTLCommandBuffer> c = [cb() retain]; [d->wcb release]; d->wcb = c; } if (s->usage == 3) { id<MTLCommandBuffer> c = [cb() retain]; [s->ucb release]; s->ucb = c; } }
X(UpdateSubresource1, void, obj *r, uint32_t sub, const uint32_t *box, const void *p, uint32_t rp, uint32_t dp, uint32_t fl) { w_ID3D11DeviceContext_UpdateSubresource(self, r, sub, box, p, rp, dp); }   /* NO_OVERWRITE / DISCARD only allow skipping work */
X(CopySubresourceRegion, void, obj *d, uint32_t ds, uint32_t x, uint32_t y, uint32_t z, obj *s, uint32_t ss, const uint32_t *box) { POOL; copysub(d, ds, x, y, z, s, ss, box); copied(d, s); }
X(CopySubresourceRegion1, void, obj *d, uint32_t ds, uint32_t x, uint32_t y, uint32_t z, obj *s, uint32_t ss, const uint32_t *box, uint32_t fl) { POOL; copysub(d, ds, x, y, z, s, ss, box); copied(d, s); }   /* the copy flags only allow a driver to skip work */
X(CopyResource, void, obj *d, obj *s) { POOL; uint32_t n = d->kind == K_BUF ? 1 : d->mips * d->arr; for (uint32_t i = 0; i < n; i++) copysub(d, i, 0, 0, 0, s, i, 0); copied(d, s); }
X(GenerateMips, void, obj *v) { POOL; if (v->tex && v->tex.mipmapLevelCount > 1) { id<MTLBlitCommandEncoder> e = blit(); [e generateMipmapsForTexture:v->tex]; [e endEncoding]; } }
X(ResolveSubresource, void, obj *d, uint32_t ds, obj *s, uint32_t ss, uint32_t f) { POOL; end_enc(); MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; p.colorAttachments[0].texture = s->tex; p.colorAttachments[0].slice = ss; p.colorAttachments[0].loadAction = MTLLoadActionLoad; p.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve; p.colorAttachments[0].resolveTexture = d->tex; p.colorAttachments[0].resolveLevel = ds % d->mips; p.colorAttachments[0].resolveSlice = ds / d->mips; [[cb() renderCommandEncoderWithDescriptor:p] endEncoding]; }
/* an image is cleared by a render pass that only clears; its texture must have been made drawable */
static void clear_image(obj *v, const double *c) { end_enc(); if (!(v->res->tex.usage & MTLTextureUsageRenderTarget)) { static int n; if (n++ < 3) fprintf(stderr, "d3d11: clear of a not drawable image, format %u\n", v->vfmt); return; } uint32_t nk = v->res->dim == 3 ? (uint32_t)(v->res->d >> v->vmip ? v->res->d >> v->vmip : 1) : v->vcount ? v->vcount : 1; for (uint32_t k = 0; k < nk; k++) { MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; attach(p.colorAttachments[0], v); if (v->res->dim == 3) p.colorAttachments[0].depthPlane = k; else if (k) p.colorAttachments[0].slice = v->vslice + k; p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].clearColor = MTLClearColorMake(c[0], c[1], c[2], c[3]); [[cb() renderCommandEncoderWithDescriptor:p] endEncoding]; } }
X(ClearUnorderedAccessViewUint, void, obj *v, const uint32_t *c) { POOL; if (v->res->kind == K_BUF) { id<MTLBuffer> s = [g_dev newBufferWithLength:v->res->size options:MTLResourceStorageModeShared]; for (uint32_t i = 0; i < v->res->size / 4; i++) ((uint32_t *)s.contents)[i] = c[0]; id<MTLBlitCommandEncoder> e = blit(); [e copyFromBuffer:s sourceOffset:0 toBuffer:v->res->buf destinationOffset:0 size:v->res->size & ~3u]; [e endEncoding]; [s release]; } else { double k[4]; for (int i = 0; i < 4; i++) k[i] = c[i]; clear_image(v, k); } }
X(ClearUnorderedAccessViewFloat, void, obj *v, const float *c) { POOL; if (v->res->kind == K_BUF) w_ID3D11DeviceContext_ClearUnorderedAccessViewUint(self, v, (const uint32_t *)c); else { double k[4]; for (int i = 0; i < 4; i++) k[i] = c[i]; clear_image(v, k); } }
X(Begin, void, obj *q) { POOL; q->nq = 0; if (q->qtype == 1 || q->qtype == 5) { C.q = q; qmark(); } }
/* A query ends with the work before it. When nothing has been recorded since the last commit that is the work already sent: counting the next
   buffer instead makes a program that paces itself with an event after Present wait for the frame it is about to draw. */
X(End, void, obj *q) { POOL; if (q->qtype == 1 || q->qtype == 5) { if (g_re) [g_re setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0]; C.q = 0; } q->qser = g_cb || nclr ? g_ser : g_ser - 1; q->polls = 0; q->qval = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
X(GetData, uint32_t, obj *q, void *d, uint32_t n, uint32_t fl) { POOL; if (q->polls < 0) return 0x887a0001u; if (q->qser == g_ser && !(fl & 1)) flush(0);
    if (g_done < q->qser) { if (++q->polls < 32 || q->qser == g_ser) return 1;   /* a program that asks over and over is waiting: rest until a buffer finishes, a millisecond at most */
        struct timespec ms = {0, 1000000}; pthread_mutex_lock(&g_donem); if (g_done < q->qser) pthread_cond_timedwait_relative_np(&g_donec, &g_donem, &ms); pthread_mutex_unlock(&g_donem); if (g_done < q->qser) return 1; }
    q->polls = 0; if (!d || !n) return 0; uint64_t v = 0; if (q->qtype == 0) { *(uint32_t *)d = 1; return 0; } if (q->qtype == 1 || q->qtype == 5) { for (int i = 0; i < q->nq; i++) v += ((uint64_t *)g_vis.contents)[q->qoff[i] / 8]; if (q->qtype == 5) { *(uint32_t *)d = v != 0; return 0; } } if (q->qtype == 2) v = q->qval; memset(d, 0, n); if (q->qtype == 3) v = 1000000000; memcpy(d, &v, n < 8 ? n : 8); return 0; }
X(SetPredication, void, obj *p, int v) { if (p) { static int n; if (n++ < 3) fprintf(stderr, "d3d11: predication ignored\n"); } }
/* ---- devices, DXGI */
static int init(void) {
    if (g_dev) return 1; g_dev = MTLCreateSystemDefaultDevice(); if (!g_dev) return 0; g_q = [g_dev newCommandQueue]; g_pso = [NSMutableDictionary new]; g_vis = [g_dev newBufferWithLength:65536 options:MTLResourceStorageModeShared]; const char *dir = getenv("W64_SHADERS"); NSString *base = dir ? [NSString stringWithUTF8String:dir] : [[NSBundle mainBundle] resourcePath]; NSError *e = nil;
    g_lib = [g_dev newLibraryWithURL:[NSURL fileURLWithPath:[base stringByAppendingPathComponent:@"shaders.metallib"]] error:&e]; NSData *j = [NSData dataWithContentsOfFile:[base stringByAppendingPathComponent:@"shaders.json"]]; if (j) g_bind = [[NSJSONSerialization JSONObjectWithData:j options:0 error:nil] retain];
    MTLSamplerDescriptor *s = [[MTLSamplerDescriptor new] autorelease]; s.minFilter = s.magFilter = MTLSamplerMinMagFilterLinear; s.mipFilter = MTLSamplerMipFilterLinear; g_defsamp = [g_dev newSamplerStateWithDescriptor:s];
    fprintf(stderr, "d3d11: %s, %lu shaders\n", g_dev.name.UTF8String, g_lib ? (unsigned long)g_lib.functionNames.count : 0ul); g_device = mk(K_DEV, "ID3D11Device1", "ID3D11Device"); g_ctx = mk(K_CTX, "ID3D11DeviceContext1", "ID3D11DeviceChild ID3D11DeviceContext"); return 1; }
W64(d3d11, D3D11CreateDevice, uint32_t, void *ad, uint32_t ty, void *sw, uint32_t fl, const uint32_t *lv, uint32_t nl, uint32_t sdk, obj **dev, uint32_t *fl_out, obj **ctx) { @autoreleasepool { if (!init()) return 0x887a0004u; uint32_t L = 0xb000; if (lv && nl) { L = 0; for (uint32_t i = 0; i < nl && !L; i++) if (lv[i] <= 0xb000) L = lv[i]; if (!L) return E_INVALIDARG; } if (fl_out) *fl_out = L; if (dev) { *dev = g_device; c_addref(g_device); } if (ctx) { *ctx = g_ctx; c_addref(g_ctx); } return 0; } }
static WINAPI64 uint32_t a_desc1(obj *t, uint8_t *d) { WINAPI64 uint32_t a_desc(obj *, uint8_t *); memset(d + 304, 0, 8); return a_desc(t, d); }
WINAPI64 uint32_t a_desc(obj *t, uint8_t *d) { memset(d, 0, 304); NSString *n = g_dev.name; for (NSUInteger i = 0; i < n.length && i < 127; i++) ((uint16_t *)d)[i] = [n characterAtIndex:i]; uint32_t v[2] = {0x10de, 0x2d05}; memcpy(d + 256, v, 8); uint64_t m = g_dev.recommendedMaxWorkingSetSize, l = w64_memory_limit(); if (l && m > l / 2) m = l / 2; /* one limit for the program and its graphics */ memcpy(d + 272, &m, 8); return 0; }
W64ADDR(IDXGIAdapter1, GetDesc, a_desc) W64ADDR(IDXGIAdapter1, GetDesc1, a_desc1)
/* ---- swap chain: the back buffer is an ordinary texture, copied to the window's drawable by Present */
W64NativeView *w64_view(void *);
struct t12; static uint32_t present12(obj *s, uint32_t sync, uint32_t fl); static void sw12_make(obj *s, struct t12 *q, uint32_t n); static void swbufs(obj *s); static void sw12_count(obj *s, uint32_t n); static void *sw12_buf(obj *s, uint32_t i); static int is12(void *dev);
/* a 0 width or height means "the window's size". Take the size the program gave its window first: the Mac view may not
   be laid out yet and must not be read off the main thread. A 0 x 0 back buffer made SDL drop Direct3D 11 in 3 of 4
   ScummVM starts. Never 0: a later ResizeBuffers brings the real size. */
static void swsize(void *hwnd, uint32_t *w, uint32_t *h) {
    if (!*w || !*h) { void *w64_native_fn(const char *, const char *); WINAPI64 int (*gcr)(void *, int32_t *) = w64_native_fn("USER32.dll", "GetClientRect"); int32_t r[4] = {0};
        if (gcr && gcr(hwnd, r)) { if (!*w) *w = r[2] - r[0]; if (!*h) *h = r[3] - r[1]; } }
    if (!*w || !*h) { W64NativeView *v = w64_view(hwnd); __block CGSize z = {0, 0}; void (^g)(void) = ^{ z = v.bounds.size;
#if TARGET_OS_IOS
            if (v) z = w64_ios_guest();
#else
            z.width *= w64_backing_scale(); z.height *= w64_backing_scale();
#endif
        }; if (pthread_main_np()) g(); else dispatch_sync(dispatch_get_main_queue(), g);
        if (!*w) *w = z.width; if (!*h) *h = z.height; }
    if (!*w) *w = 1; if (!*h) *h = 1; }
/* A program's thread never sleeps in a run loop, so what it changes on a layer stays in a transaction nobody commits, and
   then every drawable of that layer is dropped (presentedTime 0): a black window over a running game. Send it now. */
static void layer_changed(void) { [CATransaction flush]; }
static obj *mkswap(const uint32_t *d) { /* DXGI_SWAP_CHAIN_DESC: w h refresh(2) fmt order scaling samples qual usage bufs pad hwnd(8) windowed effect flags */
    obj *s = mk(K_SWAP, "IDXGISwapChain1", "IDXGIObject IDXGIDeviceSubObject IDXGISwapChain"); memcpy(s->st, d, 72); void *h = *(void **)(d + 12); W64NativeView *v = w64_view(h); uint32_t aw = s->st[0], ah = s->st[1]; swsize(h, &s->st[0], &s->st[1]);
    fprintf(stderr, "d3d11: swap chain %ux%u (asked %ux%u), format %u, view %s\n", s->st[0], s->st[1], aw, ah, s->st[4], v ? "ok" : "MISSING");
    s->layer = [CAMetalLayer layer]; s->layer.device = g_dev; s->layer.pixelFormat = MTLPixelFormatBGRA8Unorm; s->layer.framebufferOnly = NO; s->layer.drawableSize = CGSizeMake(s->st[0], s->st[1]);
    CAMetalLayer *ly = [s->layer retain]; __block W64NativeWindow *wn = nil;
#if TARGET_OS_IOS
    void (^at)(void) = ^{ [CATransaction begin]; [CATransaction setDisableActions:YES];
        ly.frame = v.layer.bounds; ly.opaque = YES; ly.contentsScale = UIScreen.mainScreen.scale; [v.layer addSublayer:ly];
        [CATransaction commit]; [CATransaction flush]; wn = v.window;
        fprintf(stderr, "d3d11: ios swap chain layer on %s %.0fx%.0f\n", NSStringFromClass(v.class).UTF8String, v.bounds.size.width, v.bounds.size.height); };
#else
    s->layer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    void (^at)(void) = ^{ [CATransaction begin]; [CATransaction setDisableActions:YES];
        /* the game's layer sits on top of the window's own layer, filling it: replacing the layer of a layer-backed view is
           undone by AppKit on some Macs, which left the window showing only its background */
        v.wantsLayer = YES; ly.frame = v.layer.bounds; ly.opaque = YES;
        ly.contentsScale = w64_backing_scale();
        [v.layer addSublayer:ly]; [CATransaction commit]; [CATransaction flush]; wn = v.window;
        fprintf(stderr, "d3d11: swap chain layer on %s %.0fx%.0f points, %.0fx%.0f backing, scale %.1f (view layer %s)\n",
                v.className.UTF8String, v.bounds.size.width, v.bounds.size.height,
                [v convertRectToBacking:v.bounds].size.width, [v convertRectToBacking:v.bounds].size.height,
                ly.contentsScale, v.layer.className.UTF8String); };
#endif
    if (pthread_main_np()) at(); else dispatch_sync(dispatch_get_main_queue(), at); layer_changed(); s->win = wn;
    uint32_t f = s->st[4] == 28 || s->st[4] == 29 ? s->st[4] : s->st[4]; mktex(2, s->st[0], s->st[1], 1, 1, 1, f, 1, 0, 0x28, 0, 0, 0, &s->back); return s; }
M(IDXGIFactory1, CreateSwapChain, uint32_t, obj *t, void *dev, const uint32_t *d, obj **o) { @autoreleasepool { init(); *o = mkswap(d); if (is12(dev)) sw12_make(*o, dev, d[10]); return 0; } }
W64(d3d11, D3D11CreateDeviceAndSwapChain, uint32_t, void *ad, uint32_t ty, void *sw, uint32_t fl, const uint32_t *lv, uint32_t nl, uint32_t sdk, const uint32_t *sd, obj **sc, obj **dev, uint32_t *flo, obj **ctx) { @autoreleasepool { uint32_t r = w_d3d11_D3D11CreateDevice(ad, ty, sw, fl, lv, nl, sdk, dev, flo, ctx); if (!r && sd && sc) *sc = mkswap(sd); return r; } }
M(IDXGISwapChain, GetBuffer, uint32_t, obj *s, uint32_t i, const void *iid, obj **o) { if (s->priv) { *o = sw12_buf(s, i); return *o ? 0 : E_INVALIDARG; } *o = s->back; c_addref(s->back); return 0; }
M(IDXGISwapChain, ResizeBuffers, uint32_t, obj *s, uint32_t n, uint32_t w, uint32_t h, uint32_t f, uint32_t fl) { POOL; end_enc(); swsize(*(void **)(s->st + 12), &w, &h); s->st[0] = w; s->st[1] = h; if (f) s->st[4] = f; if (s->priv) { s->layer.drawableSize = CGSizeMake(w, h); layer_changed(); sw12_count(s, n); swbufs(s); return 0; } c_release(s->back); s->layer.drawableSize = CGSizeMake(w, h); layer_changed(); return mktex(2, w, h, 1, 1, 1, s->st[4], 1, 0, 0x28, 0, 0, 0, &s->back); }
static id<MTLRenderPipelineState> g_blitp;
/* the back buffer drawn over the whole drawable: converts the pixel format and scales to the window's size */
int pe2_present_surface(CAMetalLayer *ly, id<MTLTexture> src, id<MTLCommandBuffer> cb, void (*draw)(id<MTLTexture>, id<MTLTexture>));
static id<MTLCommandBuffer> g_pcb;   /* Direct3D 12 presents into its own command buffer */
extern id<MTLFence> pe2_present_fence;
static void present_draw(id<MTLTexture> src, id<MTLTexture> dst) {
    static MTLPixelFormat pf; if (g_blitp && pf != dst.pixelFormat) { [g_blitp release]; g_blitp = nil; }
    if (!g_blitp) {
        NSString *code = @"#include <metal_stdlib>\nusing namespace metal;\nstruct V { float4 p [[position]]; float2 t; };\n"
            "vertex V pv(uint i [[vertex_id]]) { float2 q = float2((i << 1) & 2, i & 2); V o; o.p = float4(q * float2(2, -2) + float2(-1, 1), 0, 1); o.t = q; return o; }\n"
            "fragment float4 pf(V i [[stage_in]], texture2d<float> t [[texture(0)]]) { constexpr sampler s(filter::linear, address::clamp_to_edge); return t.sample(s, i.t); }\n";
        NSError *e = nil; id<MTLLibrary> l = [g_dev newLibraryWithSource:code options:nil error:&e];
        if (!l) { static int said; if (!said++) fprintf(stderr, "d3d11: present shader did not compile: %s\n", e.localizedDescription.UTF8String); return; }
        MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new]; id<MTLFunction> v = [l newFunctionWithName:@"pv"], f = [l newFunctionWithName:@"pf"];
        d.vertexFunction = v; d.fragmentFunction = f; d.colorAttachments[0].pixelFormat = dst.pixelFormat;
        g_blitp = [g_dev newRenderPipelineStateWithDescriptor:d error:&e]; pf = dst.pixelFormat; [v release]; [f release]; [d release]; [l release];
        if (!g_blitp) { static int said; if (!said++) fprintf(stderr, "d3d11: present pipeline failed: %s\n", e.localizedDescription.UTF8String); return; }
    }
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = dst; rp.colorAttachments[0].loadAction = MTLLoadActionDontCare; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> r = [(g_pcb ? g_pcb : cb()) renderCommandEncoderWithDescriptor:rp]; if (pe2_present_fence) [r waitForFence:pe2_present_fence beforeStages:MTLRenderStageFragment]; [r setRenderPipelineState:g_blitp]; [r setFragmentTexture:src atIndex:0]; [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [r endEncoding];
}
M(IDXGISwapChain, Present, uint32_t, obj *s, uint32_t sync, uint32_t fl) { WAIT_FRONT(); if (s->priv) return present12(s, sync, fl); @autoreleasepool { end_enc(); if (fl & 1) return 0;
#if !TARGET_OS_IOS
    s->layer.displaySyncEnabled = sync != 0;
    /* Optional pacing for games that spin without waiting on IOSurface presentation. */
    static int fps = -1;
    static _Thread_local uint64_t last;
    if (fps < 0) {
        fps = getenv("W64_FPS_LIMIT") ? atoi(getenv("W64_FPS_LIMIT")) : 0;
        timing = getenv("W64_FRAME_STATS") && atoi(getenv("W64_FRAME_STATS"));
    }
    if (timing) time_present();
    if (fps > 0) {
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        uint64_t due = last + 1000000000ull / fps;
        if (due > now) [NSThread sleepForTimeInterval:(due-now) * 1e-9];
        last = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (timing && due > now) limit_ns += last - now;
    }
#endif
    static uint64_t n, t0; id<CAMetalDrawable> dr = pe2_present_surface(s->layer, s->back->tex, cb(), present_draw) ? nil : NEXT_DRAWABLE(s->layer);   /* frames reach the window as IOSurfaces (d9glue.m) */ n++; if (n == 60) fprintf(stderr, "d3d11: 60 frames presented\n"); if (n % 600 == 1) { uint64_t t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); if (n > 1) fprintf(stderr, "d3d11: %.1f fps (600 frames)\n", 600e9 / (t - t0)); t0 = t; }
    if (dr) { MTLPixelFormat p = s->back->tex.pixelFormat; id<MTLTexture> src = s->back->tex;
        /* a window layer takes BGRA, not RGBA (Apple's drivers refuse RGBA8 and keep the old format) */
        MTLPixelFormat lf = p == MTLPixelFormatRGBA8Unorm ? MTLPixelFormatBGRA8Unorm : p == MTLPixelFormatRGBA8Unorm_sRGB ? MTLPixelFormatBGRA8Unorm_sRGB : p;
        if (lf != s->layer.pixelFormat) { s->layer.pixelFormat = lf; layer_changed(); }
        if (dr.texture.pixelFormat == src.pixelFormat && dr.texture.width == src.width && dr.texture.height == src.height) {
            id<MTLBlitCommandEncoder> e = [cb() blitCommandEncoder]; [e copyFromTexture:src sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(src.width, src.height, 1) toTexture:dr.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)]; [e endEncoding];
        } else present_draw(src, dr.texture);   /* another format or size (Retina, a resized window): drawn, not copied; nothing was shown before */
        SHOW(cb(), dr); }
    const char *sd = getenv("W64_SHOT"); static uint64_t at; if (!at) at = getenv("W64_SHOT_AT") ? strtoull(getenv("W64_SHOT_AT"), 0, 0) : 30; if (sd && n % at == 0) { id<MTLBuffer> b = [g_dev newBufferWithLength:s->st[0] * s->st[1] * 4 options:MTLResourceStorageModeShared]; id<MTLBlitCommandEncoder> e = [cb() blitCommandEncoder]; [e copyFromTexture:s->back->tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(s->st[0], s->st[1], 1) toBuffer:b destinationOffset:0 destinationBytesPerRow:s->st[0] * 4 destinationBytesPerImage:s->st[0] * s->st[1] * 4]; [e endEncoding]; flush(1); FILE *f = fopen(sd, "wb"); if (f) { fwrite(b.contents, 1, b.length, f); fclose(f); } }
    flush(0); FRAME_SHOWN(); return 0; } }

M(IDXGISwapChain1, Present1, uint32_t, obj *s, uint32_t sync, uint32_t fl, void *p) { return w_IDXGISwapChain_Present(s, sync, fl); }
M(IDXGIFactory2, CreateSwapChainForHwnd, uint32_t, obj *t, void *dev, void *hwnd, const uint32_t *d, void *fs, void *out, obj **o) { @autoreleasepool { init(); uint32_t k[18] = {d[0], d[1], 0, 1, d[2], 0, 0, d[4] ? d[4] : 1, d[5], d[6], d[7]}; memcpy(k + 12, &hwnd, 8); k[14] = 1; k[15] = d[9]; k[16] = d[11]; *o = mkswap(k); if (is12(dev)) sw12_make(*o, dev, d[7]); return 0; } }
#include "d3d12.h"
int is12(void *dev) { return dev && ((t12 *)dev)->kind == T_QUEUE; }
void *sw12_buf(obj *s, uint32_t i) { sw12 *w = s->priv; if (i >= w->n) return 0; t_addref(w->b[i]); return w->b[i]; }

/* D3DCompile: HLSL source compiled at run time (OBS builds every effect this way). The app carries the vkd3d-shader
   compiler (LGPL, Wine's HLSL compiler; Contents/Helpers/hlslc, added by convert.sh when the program imports
   d3dcompiler), which writes the same DXBC the existing shader path turns into Metal. The result is an ID3DBlob;
   a failure returns the compiler's messages as the error blob, as Windows does. */
UNK(ID3D10Blob)
M(ID3D10Blob, GetBufferPointer, void *, obj *t) { return t->shadow; }
M(ID3D10Blob, GetBufferSize, uint64_t, obj *t) { return t->size; }
static obj *blob(const void *p, size_t n) { obj *o = mk(0, "ID3D10Blob", 0); o->shadow = malloc(n ? n : 1); if (n) memcpy(o->shadow, p, n); o->size = (uint32_t)n; return o; }
static char *slurp(const char *f, size_t *n) { FILE *h = fopen(f, "rb"); if (!h) return 0; fseek(h, 0, SEEK_END); long z = ftell(h); fseek(h, 0, SEEK_SET); char *b = malloc(z > 0 ? z : 1); *n = z > 0 && fread(b, 1, z, h) == (size_t)z ? (size_t)z : 0; fclose(h); return b; }
typedef struct { const char *name, *def; } shmacro;
static WINAPI64 uint32_t d3dcompile(const void *src, uint64_t n, const char *srcname, const shmacro *defs, void *inc, const char *entry, const char *target, uint32_t f1, uint32_t f2, obj **code, obj **errs) {
    if (code) *code = 0; if (errs) *errs = 0; if (!src || !target) return 0x80070057;
    static char tool[1024]; if (!tool[0]) snprintf(tool, sizeof tool, "%s/Contents/Helpers/hlslc", [NSBundle mainBundle].bundlePath.fileSystemRepresentation);
    char dir[256]; if (!confstr(_CS_DARWIN_USER_TEMP_DIR, dir, sizeof dir)) strcpy(dir, "/tmp/");
    static int seq; char in[400], out[400], log[400]; int k = __sync_add_and_fetch(&seq, 1);
    snprintf(in, sizeof in, "%sdaisy-hlsl-%d-%d.hlsl", dir, getpid(), k); snprintf(out, sizeof out, "%s.dxbc", in); snprintf(log, sizeof log, "%s.log", in);
    FILE *h = fopen(in, "wb"); if (!h) return 0x80004005;
    for (const shmacro *d = defs; d && d->name; d++) fprintf(h, "#define %s %s\n", d->name, d->def ? d->def : "1");
    fwrite(src, 1, n, h); fclose(h);
    /* Direct3D 9 feature levels of a shader model 4 profile (vs_4_0_level_9_3) compile as plain shader model 4 */
    char prof[32]; snprintf(prof, sizeof prof, "%s", target); char *lv = strstr(prof, "_level_"); if (lv) *lv = 0;
    char *argv[] = {tool, "-x", "hlsl", "-b", "dxbc-tpf", "-p", prof, "-e", (char *)(entry ? entry : "main"), "-o", out, in, 0};
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa); posix_spawn_file_actions_addopen(&fa, 2, log, O_WRONLY | O_CREAT | O_TRUNC, 0600); posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    pid_t pid; int st = -1; extern char **environ;
    if (posix_spawn(&pid, tool, &fa, 0, argv, environ) == 0) while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    posix_spawn_file_actions_destroy(&fa);
    size_t on = 0, ln = 0; char *ob = WIFEXITED(st) && !WEXITSTATUS(st) ? slurp(out, &on) : 0; char *lb = slurp(log, &ln);
    unlink(in); unlink(out); unlink(log);
    if (ob && on) { if (code) *code = blob(ob, on); else free(ob); if (errs && lb && ln) *errs = blob(lb, ln + 1); free(lb); return 0; }
    free(ob); fprintf(stderr, "d3d11: D3DCompile %s (%s) failed: %.*s\n", entry ? entry : "main", target, (int)(ln < 400 ? ln : 400), lb ? lb : "no compiler");
    if (errs) { const char *m = lb && ln ? lb : "DAISY: the HLSL compiler (Contents/Helpers/hlslc) is missing"; *errs = blob(m, strlen(m) + 1); }
    free(lb); return 0x80004005; }
/* every D3DCompiler version a program may ask for by name (OBS tries 49 down to 33) */
W64ADDR(d3dcompiler_47, D3DCompile, d3dcompile) W64ADDR(d3dcompiler_46, D3DCompile, d3dcompile) W64ADDR(d3dcompiler_43, D3DCompile, d3dcompile)
/* an empty blob of the size asked for: OBS builds its shader cache entries in one */
static WINAPI64 int32_t d3dcreateblob(uint64_t n, obj **o) { if (!o) return 0x80070057; *o = blob(0, 0); if (n) { free((*o)->shadow); (*o)->shadow = calloc(1, n); (*o)->size = (uint32_t)n; } return 0; }
W64ADDR(d3dcompiler_47, D3DCreateBlob, d3dcreateblob) W64ADDR(d3dcompiler_46, D3DCreateBlob, d3dcreateblob) W64ADDR(d3dcompiler_43, D3DCreateBlob, d3dcreateblob)
