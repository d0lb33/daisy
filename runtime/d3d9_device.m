/* IDirect3DDevice9 objects, state and resources on Metal (draws are in d3d9_draw.m).
 *
 * Objects handed to the game live in low memory ({vtbl, ref, native pointer}); their Metal state lives in a native
 * struct. Texture locks return low-memory shadows that are uploaded by a blit on unlock; vertex and index buffers are
 * Metal buffers made directly over low pages. One command buffer per frame; a render pass opens lazily on the first
 * draw or clear for the bound targets and closes when targets change, an upload needs a blit, or the frame ends.
 */
#include "d3d9_priv.h"
#ifdef DAISY_TOUCH_CONTROLLER
#import "PerfMonitor.h"      /* what the HUD and the log are made from */
#endif
#ifdef DAISY_IOS_D3D9
#include "bc_upload.h"
#endif
#include <TargetConditionals.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <sys/resource.h>
#include <pthread.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif
#include <stdio.h>
#include <stdlib.h>

static int g_tr = -1;
#define TR(...) do { if (g_tr < 0) g_tr = getenv("PE2_TRACE_D3D") != 0; if (g_tr) fprintf(stderr, __VA_ARGS__); } while (0)
CAMetalLayer *pe2_window_layer(gp h);
__attribute__((weak)) void pe2_layer_trace(CAMetalLayer *ly);
__attribute__((weak)) int pe2_present_surface(CAMetalLayer *ly, id<MTLTexture> src, id<MTLCommandBuffer> cb, void (*draw)(id<MTLTexture>, id<MTLTexture>));
void pe2_window_size(gp h, int *cw, int *ch);
void pe2_d3d_caps(uint32_t *c);
device *g_dev;
static _Atomic uint64_t d3d_gpu_ns;   /* what the GPU was busy for since the last report, added up as command buffers finish */

/* ---------------- formats (unsupported packed 16-bit formats are widened to BGRA8 on upload) ---------------- */
#define SWZ(r, g, b, a) {MTLTextureSwizzle##r, MTLTextureSwizzle##g, MTLTextureSwizzle##b, MTLTextureSwizzle##a}
static const fmtinfo FMTS[] = {
    {20, MTLPixelFormatBGRA8Unorm, 3, 1, CV_888, 0, 0, {0}, 0},   /* R8G8B8: 3 bytes a texel (b, g, r), no 24-bit format in Metal */
    {21, MTLPixelFormatBGRA8Unorm, 4, 1, 0, 0, 0, {0}, 0},
    {22, MTLPixelFormatBGRA8Unorm, 4, 1, 0, 0, 0, SWZ(Red, Green, Blue, One), 1},
    {23, MTLPixelFormatBGRA8Unorm, 2, 1, CV_565, 0, 0, {0}, 0},
    {24, MTLPixelFormatBGRA8Unorm, 2, 1, CV_X1555, 0, 0, {0}, 0},
    {25, MTLPixelFormatBGRA8Unorm, 2, 1, CV_1555, 0, 0, {0}, 0},
    {26, MTLPixelFormatBGRA8Unorm, 2, 1, CV_4444, 0, 0, {0}, 0},
    {28, MTLPixelFormatA8Unorm, 1, 1, 0, 0, 0, {0}, 0},
    {31, MTLPixelFormatRGB10A2Unorm, 4, 1, 0, 0, 0, {0}, 0},
    {32, MTLPixelFormatRGBA8Unorm, 4, 1, 0, 0, 0, {0}, 0},
    {34, MTLPixelFormatRG16Unorm, 4, 1, 0, 0, 0, SWZ(Red, Green, One, One), 1},
    {36, MTLPixelFormatRGBA16Unorm, 8, 1, 0, 0, 0, {0}, 0},
    {50, MTLPixelFormatR8Unorm, 1, 1, 0, 0, 0, SWZ(Red, Red, Red, One), 1},
    {51, MTLPixelFormatRG8Unorm, 2, 1, 0, 0, 0, SWZ(Red, Red, Red, Green), 1},
    {60, MTLPixelFormatRG8Snorm, 2, 1, 0, 0, 0, SWZ(Red, Green, One, One), 1},
    {63, MTLPixelFormatRGBA8Snorm, 4, 1, 0, 0, 0, {0}, 0},
    {64, MTLPixelFormatRG16Snorm, 4, 1, 0, 0, 0, SWZ(Red, Green, One, One), 1},   /* D3DFMT_V16U16 */
    {111, MTLPixelFormatR16Float, 2, 1, 0, 0, 0, SWZ(Red, One, One, One), 1},
    {112, MTLPixelFormatRG16Float, 4, 1, 0, 0, 0, SWZ(Red, Green, One, One), 1},
    {113, MTLPixelFormatRGBA16Float, 8, 1, 0, 0, 0, {0}, 0},
    {114, MTLPixelFormatR32Float, 4, 1, 0, 0, 0, SWZ(Red, One, One, One), 1},
    {115, MTLPixelFormatRG32Float, 8, 1, 0, 0, 0, SWZ(Red, Green, One, One), 1},
    {116, MTLPixelFormatRGBA32Float, 16, 1, 0, 0, 0, {0}, 0},
    {0x31545844, MTLPixelFormatBC1_RGBA, 8, 4, 0, 0, 0, {0}, 0},
    {0x32545844, MTLPixelFormatBC2_RGBA, 16, 4, 0, 0, 0, {0}, 0},
    {0x33545844, MTLPixelFormatBC2_RGBA, 16, 4, 0, 0, 0, {0}, 0},
    {0x34545844, MTLPixelFormatBC3_RGBA, 16, 4, 0, 0, 0, {0}, 0},
    {0x35545844, MTLPixelFormatBC3_RGBA, 16, 4, 0, 0, 0, {0}, 0},
    {75, MTLPixelFormatDepth32Float_Stencil8, 4, 1, 0, 1, 1, {0}, 0},
    {77, MTLPixelFormatDepth32Float_Stencil8, 4, 1, 0, 1, 1, {0}, 0},
    {71, MTLPixelFormatDepth32Float, 4, 1, 0, 1, 0, {0}, 0},
    {80, MTLPixelFormatDepth16Unorm, 2, 1, 0, 1, 0, {0}, 0},
    {70, MTLPixelFormatDepth16Unorm, 2, 1, 0, 1, 0, {0}, 0},
    {0x5A544E49, MTLPixelFormatDepth32Float_Stencil8, 4, 1, 0, 1, 1, {0}, 0},
};
static const fmtinfo *fmt_of(uint32_t f) { for (size_t i = 0; i < sizeof FMTS / sizeof *FMTS; i++) if (FMTS[i].d3d == f) return &FMTS[i]; return 0; }

#include "d3d9_common.h"     /* the objects and the state, which no graphics system is part of */

/* ---------------- command stream ---------------- */
void cmd_begin(device *d) {
    if (d->cmd) return;
    d->cmd = [[d->q commandBuffer] retain];
    d->submit++;
    uint64_t id_ = d->submit; device *dd = d;
    [d->cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
        if (cb.status == MTLCommandBufferStatusError) fprintf(stderr, "d3d: command buffer failed: %s\n", cb.error.localizedDescription.UTF8String);
#ifdef DAISY_TOUCH_CONTROLLER
        daisy_gpu_ran(cb.GPUStartTime, cb.GPUEndTime);
#endif
        atomic_fetch_add(&d3d_gpu_ns, cb.GPUEndTime > cb.GPUStartTime ? (uint64_t)(1e9 * (cb.GPUEndTime - cb.GPUStartTime)) : 0);
        atomic_store(&dd->done, id_);
    }];
}
void enc_end(device *d) { if (d->enc) { [d->enc endEncoding]; [d->enc release]; d->enc = nil; } }
void cmd_commit(device *d, int wait) {
    enc_end(d);
    if (!d->cmd) return;
    [d->cmd commit];
    if (wait) [d->cmd waitUntilCompleted];
    [d->cmd release]; d->cmd = nil;
}
static void wait_for(device *d, uint64_t id_) {
    if (id_ == 0 || atomic_load(&d->done) >= id_) return;
    if (d->cmd && id_ >= d->submit) { cmd_commit(d, 0); }
    while (atomic_load(&d->done) < id_) usleep(100);
}

/* ---------------- textures ---------------- */
static res *tex_create(device *d, int kind, uint32_t w, uint32_t h, uint32_t dep, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool) {
    const fmtinfo *fi = fmt_of(fmt);
    if (!fi) { fprintf(stderr, "d3d: texture format %#x not supported\n", fmt); return 0; }
    if (!w) w = 1; if (!h) h = 1; if (!dep) dep = 1;
    res *t = res_new(kind);
    t->fmt = fmt; t->usage = usage; t->pool = pool; t->w = w; t->h = h; t->d = dep; t->fi = fi;
    uint32_t maxl = mipcount(w, h, kind == K_VOL ? dep : 1);
    t->levels = levels == 0 || levels > maxl ? maxl : levels;
    if (usage & 0x400) t->levels = maxl;           /* D3DUSAGE_AUTOGENMIPMAP */
    t->faces = kind == K_CUBE ? 6 : 1;
    MTLTextureDescriptor *td = [MTLTextureDescriptor new];
    td.textureType = kind == K_CUBE ? MTLTextureTypeCube : kind == K_VOL ? MTLTextureType3D : MTLTextureType2D;
    td.pixelFormat = fi->mtl;
#ifdef DAISY_IOS_D3D9
    if (fi->block == 4 && !d->dev.supportsBCTextureCompression) td.pixelFormat = MTLPixelFormatRGBA8Unorm;
#endif
    td.width = w; td.height = h; td.depth = kind == K_VOL ? dep : 1; td.mipmapLevelCount = t->levels;
    td.usage = MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
    if ((usage & 3) || fi->depth) td.usage |= MTLTextureUsageRenderTarget;
    td.storageMode = MTLStorageModePrivate;
    t->tex = [d->dev newTextureWithDescriptor:td]; d->n_tex++;
    [td release];
    if (!t->tex) { fprintf(stderr, "d3d: newTexture %ux%u fmt %#x failed\n", w, h, fmt); return 0; }
    if (fi->has_sw) t->view = [t->tex newTextureViewWithPixelFormat:fi->mtl textureType:t->tex.textureType levels:NSMakeRange(0, t->levels) slices:NSMakeRange(0, t->faces) swizzle:fi->sw];
    else t->view = [t->tex retain];
    uint32_t nsub = t->levels * t->faces;
    atomic_fetch_add(&g_mem_tex, t->tex.allocatedSize);
    t->sub_obj = calloc(nsub, 4); t->shadow = calloc(nsub, sizeof(uint8_t *)); t->pitch = calloc(nsub, 4); t->slice = calloc(nsub, 4);
    if (fi->depth || (usage & 1)) {          /* targets start defined: clear them once */
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        if (fi->depth) {
            rp.depthAttachment.texture = t->tex; rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = 1.0; rp.depthAttachment.storeAction = MTLStoreActionStore;
            if (fi->stencil) { rp.stencilAttachment.texture = t->tex; rp.stencilAttachment.loadAction = MTLLoadActionClear; rp.stencilAttachment.storeAction = MTLStoreActionStore; }
        } else { rp.colorAttachments[0].texture = t->tex; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore; rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1); }
        if (kind == K_TEX) { enc_end(d); cmd_begin(d); id<MTLRenderCommandEncoder> e = [d->cmd renderCommandEncoderWithDescriptor:rp]; [e endEncoding]; }
    }
    return t;
}
static void readback(device *d, res *t, uint32_t l, uint32_t face) {
    uint32_t i = face * t->levels + l, pitch, rows; level_pitch(t, l, &pitch, &rows);
    uint32_t w, h, dd; level_dims(t, l, &w, &h, &dd);
    if (t->fi->cv || t->fi->depth || (t->fi->block == 4 && t->tex.pixelFormat == MTLPixelFormatRGBA8Unorm)) return;
    id<MTLBuffer> b = [d->dev newBufferWithLength:pitch * rows * dd options:MTLResourceStorageModeShared];
    enc_end(d); cmd_begin(d);
    id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder];
    [be copyFromTexture:t->tex sourceSlice:face sourceLevel:l sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, dd)
               toBuffer:b destinationOffset:0 destinationBytesPerRow:pitch destinationBytesPerImage:pitch * rows];
    [be endEncoding];
    cmd_commit(d, 1); cmd_begin(d);
    memcpy(t->shadow[i], b.contents, pitch * rows * dd);
    [b release];
    t->gpu_dirty = 0;
}
static uint8_t *lock_sub(device *d, res *t, uint32_t l, uint32_t face, uint32_t *pitch_out, uint32_t *slice_out) {
    uint32_t i = face * t->levels + l, pitch, rows; level_pitch(t, l, &pitch, &rows);
    uint32_t w, h, dd; level_dims(t, l, &w, &h, &dd);
    if (!t->shadow[i]) { t->shadow[i] = SH_ALLOC(pitch * rows * dd); atomic_fetch_add(&g_mem_shadow, pitch * rows * dd); t->pitch[i] = pitch; t->slice[i] = pitch * rows; }
    if (t->gpu_dirty) readback(d, t, l, face);
    *pitch_out = pitch; if (slice_out) *slice_out = pitch * rows;
    return t->shadow[i];
}
static void upload_sub(device *d, res *t, uint32_t l, uint32_t face) {
    double t0 = CACurrentMediaTime();
    uint32_t i = face * t->levels + l, pitch, rows; level_pitch(t, l, &pitch, &rows);
    uint32_t w, h, dd; level_dims(t, l, &w, &h, &dd);
    if (!t->shadow[i] || t->fi->depth) return;
    int decode = t->fi->block == 4 && t->tex.pixelFormat == MTLPixelFormatRGBA8Unorm;
    if (decode) rows = h;
    uint32_t dpitch = (t->fi->cv || decode) ? w * 4 : pitch;
    id<MTLBuffer> b = [d->dev newBufferWithLength:dpitch * rows * dd options:MTLResourceStorageModeShared];
    if (!b) return;
#ifdef DAISY_IOS_D3D9
    if (decode) unpack_bc(t->shadow[i], b.contents, w, h, dd, (t->fmt >> 24) - '0');
    else
#endif
    if (t->fi->cv) { for (uint32_t z = 0; z < dd; z++) for (uint32_t y = 0; y < rows; y++) convert_row(t->fi, t->shadow[i] + z * pitch * rows + y * pitch, (uint8_t *)b.contents + z * dpitch * rows + y * dpitch, w); }
    else memcpy(b.contents, t->shadow[i], pitch * rows * dd);
    enc_end(d); cmd_begin(d);
    id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder];
    [be copyFromBuffer:b sourceOffset:0 sourceBytesPerRow:dpitch sourceBytesPerImage:t->kind == K_VOL ? dpitch * rows : 0 sourceSize:MTLSizeMake(w, h, dd)
             toTexture:t->tex destinationSlice:face destinationLevel:l destinationOrigin:MTLOriginMake(0, 0, 0)];
    if ((t->usage & 0x400) && l == 0 && t->levels > 1) [be generateMipmapsForTexture:t->tex];
    [be endEncoding];
    [b release];
    d->t_upload += CACurrentMediaTime() - t0; d->n_up++; d->up_bytes += dpitch * rows * dd;
}

/* ---------------- buffers ---------------- */
static backing *bk_new(device *d, uint32_t size) {
    for (backing **pp = &d->free_bk; *pp; pp = &(*pp)->next) {
        backing *b = *pp;
        if (b->size >= size && b->size <= size * 2 + 4096 && b->last_use <= atomic_load(&d->done)) { *pp = b->next; b->next = 0; atomic_fetch_sub(&g_mem_idle, b->size); return b; }
    }
    if (size > UINT32_MAX - 0xfff) return 0;
    backing *b = calloc(1, sizeof *b);
    if (!b) return 0;
    b->size = (size + 0xfff) & ~0xfffu;
    gp addr = pages_alloc(b->size);
    if (!addr) { fprintf(stderr, "d3d: out of low memory for a %u byte buffer\n", size); free(b); return 0; }
    b->mem = P(addr);
#ifdef DAISY_IOS_D3D9
    /* Guest pages are not necessarily valid Metal no-copy allocations on iOS. */
    b->buf = [d->dev newBufferWithLength:b->size options:MTLResourceStorageModeShared];
    if (b->buf) memcpy(b->buf.contents, b->mem, size);
#else
    b->buf = [d->dev newBufferWithBytesNoCopy:b->mem length:b->size options:MTLResourceStorageModeShared deallocator:nil];
#endif
    if (!b->buf) { pages_free(addr, b->size); free(b); return 0; }
    atomic_fetch_add(&g_mem_buf, b->size);
    return b;
}
static void bk_retire(device *d, backing *b) { b->retired = g_sweep; b->next = d->free_bk; d->free_bk = b; atomic_fetch_add(&g_mem_idle, b->size); }
static void bk_trim(device *d) {                                   /* buffers nothing has asked for in two seconds */
    for (backing **pp = &d->free_bk; *pp;) {
        backing *b = *pp;
        if (g_sweep - b->retired < 120 || b->last_use > atomic_load(&d->done)) { pp = &b->next; continue; }
        *pp = b->next; [b->buf release]; pages_free(A32(b->mem), b->size);
        atomic_fetch_sub(&g_mem_buf, b->size); atomic_fetch_sub(&g_mem_idle, b->size); free(b);
    }
}

static void res_free(device *d, res *t) {
    if (t->tex) {                                                  /* command buffers keep the textures they use */
        atomic_fetch_sub(&g_mem_tex, t->tex.allocatedSize);
        [t->view release]; [t->tex release]; t->view = t->tex = nil;
        for (uint32_t i = 0; i < t->levels * t->faces; i++) {
            if (t->shadow[i]) { uint32_t w, h, dd; level_dims(t, i % t->levels, &w, &h, &dd); atomic_fetch_sub(&g_mem_shadow, t->slice[i] * dd); SH_FREE(t->shadow[i]); }
            if (t->sub_obj[i]) spare(R(t->sub_obj[i]));
        }
        free(t->sub_obj); free(t->shadow); free(t->pitch); free(t->slice); t->sub_obj = t->pitch = t->slice = 0; t->shadow = 0; t->levels = 0;
    }
    if (t->bk) { bk_retire(d, t->bk); t->bk = 0; }
    g_freed++; spare(t);
}
static void make_backbuffer(device *d) {
    uint32_t w = d->pp[0], h = d->pp[1];
    if (!w || !h) { int cw, ch; pe2_window_size(d->hwnd, &cw, &ch); w = cw; h = ch; d->pp[0] = w; d->pp[1] = h; }
    uint32_t f = d->pp[2] == 22 || d->pp[2] == 0 ? 21 : d->pp[2];
    res *bb = d->bb, *ds = d->ds_auto;
    d->bb = surf_create(d, w, h, f, 1);
    d->ds_auto = d->pp[9] ? surf_create(d, w, h, d->pp[10], 2) : 0;
    d->rt[0] = d->bb; d->ds = d->ds_auto;
    if (bb) res_release(bb); if (ds) res_release(ds);
    d->layer.drawableSize = CGSizeMake(w, h); [CATransaction flush];   /* this thread never sleeps in a run loop: send the change now */
    extern void pe2_set_mode(gp, int, int);
    if (!d->pp[8]) pe2_set_mode(d->hwnd, w, h);      /* exclusive fullscreen: the display is now this mode */
    set_default_viewport(d);
}
COM(IDirect3D9, CreateDevice, 7) {
    @autoreleasepool {
        uint32_t ppv[14]; gp ph = pp_in(ppv, P(a[5])); uint32_t *pp = ppv;
        fprintf(stderr, "d3d: CreateDevice %ux%u fmt %u windowed %u depth %u/%u\n", pp[0], pp[1], pp[2], pp[8], pp[9], pp[10]);
        device *d = calloc(1, sizeof *d); g_dev = d;
        d->dev = MTLCreateSystemDefaultDevice(); d->q = [d->dev newCommandQueue];
        memcpy(d->pp, pp, 56); d->hwnd = ph ? ph : a[3];
        d->layer = [pe2_window_layer(d->hwnd) retain];
        if (!d->layer) { fprintf(stderr, "d3d: no window layer\n"); return D3DERR_INVALIDCALL; }
        d->layer.device = d->dev; d->layer.pixelFormat = MTLPixelFormatBGRA8Unorm; d->layer.framebufferOnly = NO;
#if !TARGET_OS_IOS
        d->layer.displaySyncEnabled = pp[13] != 0x80000000u && !getenv("PE2_NO_VSYNC");
#endif
        [CATransaction flush];   /* the layer's device and format reach the compositor; without it every frame was dropped (presentedTime 0) */
        d->inflight = dispatch_semaphore_create(2);
        d->libs = [NSMutableDictionary new]; d->pipes = [NSMutableDictionary new]; d->dss = [NSMutableDictionary new];
        d->samplers = [NSMutableDictionary new]; d->fvfdecls = [NSMutableDictionary new];
        for (int i = 0; i < 3; i++) d->ring[i] = [d->dev newBufferWithLength:32u << 20 options:MTLResourceStorageModeShared];
        cmd_begin(d);
        make_backbuffer(d);
        state_defaults(d);
        set_default_viewport(d);   /* state_defaults clears the state, and the default viewport is the whole back buffer */
        if (!g_dev_vt) g_dev_vt = com_vtable("IDirect3DDevice9", DEV_M, 119);
        uint32_t *o = com_new(g_dev_vt, 16); d->obj = LO32(o);
        PUTOBJ(a[6], d->obj);
#ifdef DAISY_IOS_D3D9
        extern void d3d_warm_start(device *); d3d_warm_start(d);
#endif
        fprintf(stderr, "d3d: Metal device %s\n", d->dev.name.UTF8String);
        return D3D_OK;
    }
}

static int g_frames; static double g_t0;
/* Frame dump: with PE2_SHOT_DIR set, the back buffer is written as PNG every PE2_SHOT_EVERY frames (default 300).
   This is the frame the game rendered, not a photo of the screen. */
#import <ImageIO/ImageIO.h>
#import <CoreServices/CoreServices.h>
static void dump_frame(device *d, uint64_t n) {
    res *bt = d->bb->parent; uint32_t w = bt->w, h = bt->h;
    id<MTLBuffer> b = [d->dev newBufferWithLength:w * h * 4 options:MTLResourceStorageModeShared];
    id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder];
    [be copyFromTexture:bt->tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
               toBuffer:b destinationOffset:0 destinationBytesPerRow:w * 4 destinationBytesPerImage:w * h * 4];
    [be endEncoding];
    cmd_commit(d, 1); cmd_begin(d);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(b.contents, w, h, 8, w * 4, cs, kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    char path[1024]; snprintf(path, sizeof path, "%s/frame_%06llu.png", getenv("PE2_SHOT_DIR"), n);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(0, (const UInt8 *)path, strlen(path), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, 0);
    CGImageDestinationAddImage(dst, img, 0); CGImageDestinationFinalize(dst);
    CFRelease(dst); CFRelease(url); CGImageRelease(img); CGContextRelease(ctx); CGColorSpaceRelease(cs); [b release];
    fprintf(stderr, "d3d: wrote %s\n", path);
}
static uint64_t g_total_frames;
uint64_t pe2_frame_no(void) { return g_total_frames; }
/* A steady frame rate hides single late frames, so each 5 second report also says how many took over 50 ms, and what
   the worst one spent its time on: making shaders and pipelines, uploading textures and buffers, waiting for the
   GPU and screen, or encoding draws. "other" is the game's own code, and the part of it this thread spent in file
   reads, in waits, sleeps and locks, and in loops that wait on the clock. "running" is the frame's time on a CPU: much less than the frame, with little
   waiting, means the thread was kept off one. */
static double g_last, g_worst; static int g_late; static uint32_t g_pipes, g_skips, g_passes, g_ups, g_texs; static uint64_t g_up_bytes; static double g_part[5], g_file, g_idle, g_clock, g_cpu;
/* The worst frame says nothing of the usual one, and a frame that holds the rate by waiting looks as busy as a slow
   one. So each report also gives the average frame, with the program's waiting on the clock apart from its work, and
   what the processor did for the whole process: how fast its fast cores ran tells a slowed-down phone from a program
   with more to do. */
static struct { int n; double t, part[5], own[7], cpu; } g_sum;
#ifndef DAISY_TOUCH_CONTROLLER                 /* the monitor has this line for every renderer (ios/PerfMonitor.m) */
extern int proc_pid_rusage(int pid, int flavor, rusage_info_t *out);
static struct rusage_info_v6 g_use; static double g_use_at;
static void processor_report(double now, int frames) {
    struct rusage_info_v6 u; memset(&u, 0, sizeof u);
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, (rusage_info_t *)&u)) return;
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    double s = 1e-9 * tb.numer / tb.denom, all = s * (u.ri_user_time + u.ri_system_time - g_use.ri_user_time - g_use.ri_system_time),
           fast = s * (u.ri_user_ptime + u.ri_system_ptime - g_use.ri_user_ptime - g_use.ri_system_ptime), queued = s * (u.ri_runnable_time - g_use.ri_runnable_time) - all;
    if (g_use_at && all > 0 && frames)
        fprintf(stderr, "d3d: processor: %.2f GHz on average (fast cores %.2f for %.0f%% of the time, others %.2f); %.1f cores busy, %.1f ms/frame queued for one; %.0f M instructions/frame\n",
                (u.ri_cycles - g_use.ri_cycles) / all / 1e9, fast > 0 ? (u.ri_pcycles - g_use.ri_pcycles) / fast / 1e9 : 0, 100 * fast / all,
                all > fast ? (u.ri_cycles - g_use.ri_cycles - (u.ri_pcycles - g_use.ri_pcycles)) / (all - fast) / 1e9 : 0,
                all / (now - g_use_at), queued > 0 ? 1e3 * queued / frames : 0, (u.ri_instructions - g_use.ri_instructions) / 1e6 / frames);
    g_use = u; g_use_at = now;
}
#endif
static void frame_time(device *d, double now) {
    double t = g_last ? now - g_last : 0; g_last = now;
    if (t > 0.05) g_late++;
    static double own0[7], cpu0; double own[7], cpu = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) / 1e9; pe2_thread_times(own);
    double part[5] = {d->t_shader, d->t_pipe, d->t_upload, d->t_wait, d->t_draw};
    if (t > g_worst) { g_worst = t; memcpy(g_part, part, sizeof part); g_file = own[0] - own0[0]; g_idle = own[1] - own0[1]; g_clock = own[2] - own0[2]; g_cpu = cpu - cpu0; }
    if (t > 0) {
        g_sum.n++; g_sum.t += t; g_sum.cpu += cpu - cpu0;
        for (int i = 0; i < 5; i++) { g_sum.part[i] += part[i]; g_sum.own[i] += own[i] - own0[i]; }
        g_sum.own[6] += own[6] - own0[6]; if (own[5] > g_sum.own[5]) g_sum.own[5] = own[5];
    }
#ifdef DAISY_TOUCH_CONTROLLER
    static uint64_t draws0; if (d->draws < draws0) draws0 = 0;      /* the report starts it again */
    daisy_frame_detail(&(daisy_frame_parts){part[0], part[1], part[2], part[3], part[4], own[0] - own0[0], own[1] - own0[1], own[2] - own0[2], cpu - cpu0,
        (uint32_t)(d->draws - draws0), d->n_pass, d->n_up, (uint32_t)(d->up_bytes >> 10), d->n_tex, d->n_pipe});
    draws0 = d->draws;
#endif
    g_passes += d->n_pass; g_ups += d->n_up; g_up_bytes += d->up_bytes; g_texs += d->n_tex; d->n_pass = d->n_up = d->n_tex = 0; d->up_bytes = 0;
    memcpy(own0, own, sizeof own); cpu0 = cpu;
    g_pipes += d->n_pipe; g_skips += d->n_skip; d->n_pipe = d->n_skip = 0; d->t_shader = d->t_pipe = d->t_upload = d->t_wait = d->t_draw = 0;
}
/* what the program's resources take, and on iOS how much more the app may use before the system ends it */
static void memory_report(void) {
    fprintf(stderr, "d3d: memory: textures %lld MB, their copies %lld, buffers %lld (%lld unused); %u resources freed", g_mem_tex >> 20, g_mem_shadow >> 20, g_mem_buf >> 20, g_mem_idle >> 20, g_freed);
#if TARGET_OS_IPHONE
    fprintf(stderr, "; the app may use %zu MB more", os_proc_available_memory() >> 20);
#endif
    fprintf(stderr, "\n"); g_freed = 0;
}
static void frame_report(double now) {
    double o = g_worst; for (int i = 0; i < 5; i++) o -= g_part[i];
    fprintf(stderr, "d3d: %d late frames, %u new pipelines (%u draws left out meanwhile), worst %.0f ms: shaders %.0f, pipelines %.0f, uploads %.0f, waits %.0f, draws %.0f, other %.0f (files %.0f, idle %.0f, clock %.0f); running %.0f\n",
            g_late, g_pipes, g_skips, 1e3 * g_worst, 1e3 * g_part[0], 1e3 * g_part[1], 1e3 * g_part[2], 1e3 * g_part[3], 1e3 * g_part[4], 1e3 * o, 1e3 * g_file, 1e3 * g_idle, 1e3 * g_clock, 1e3 * g_cpu);
    uint64_t gpu = atomic_exchange(&d3d_gpu_ns, 0); int n = g_sum.n;
    if (n) {
        double k = 1e3 / n, *p = g_sum.part, *w = g_sum.own, work = g_sum.t - w[0] - w[1] - w[2]; for (int i = 0; i < 5; i++) work -= p[i];
        fprintf(stderr, "d3d: average frame %.1f ms: game %.1f, draws %.1f, shaders and uploads %.1f, GPU and screen %.1f, files %.1f, idle %.1f, clock %.1f; running %.1f; all threads waited %.1f on the clock (%.0f rests, late %.2f, worst %.1f); GPU busy %.1f\n",
                k * g_sum.t, k * work, k * p[4], k * (p[0] + p[1] + p[2]), k * p[3], k * w[0], k * w[1], k * w[2], k * g_sum.cpu, k * w[6], w[3] / n, w[3] ? 1e3 * w[4] / w[3] : 0, 1e3 * w[5], gpu / 1e6 / n);
    }
#ifndef DAISY_TOUCH_CONTROLLER
    processor_report(now, n);
#endif
    if (n) fprintf(stderr, "d3d: per frame: %.0f passes, %.1f uploads of %.2f MB, %.1f textures made\n", (double)g_passes / n, (double)g_ups / n, g_up_bytes / 1048576.0 / n, (double)g_texs / n);
    g_passes = g_ups = g_texs = 0; g_up_bytes = 0;
    memory_report();
    g_worst = 0; g_late = 0; g_pipes = g_skips = 0; memset(&g_sum, 0, sizeof g_sum);
}
#if TARGET_OS_IPHONE
/* iOS refuses GPU work from an app in the background: the program waits at its next frame until it is back. */
static dispatch_semaphore_t g_front; static _Atomic int g_away;
static void watch_background(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        g_front = dispatch_semaphore_create(0); NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
        [nc addObserverForName:@"UIApplicationDidEnterBackgroundNotification" object:nil queue:nil usingBlock:^(NSNotification *n) { g_away = 1; }];
        [nc addObserverForName:@"UIApplicationWillEnterForegroundNotification" object:nil queue:nil usingBlock:^(NSNotification *n) { if (atomic_exchange(&g_away, 0)) dispatch_semaphore_signal(g_front); }];
    });
}
static void wait_front(void) {
    watch_background();
    if (!g_away) return;
    while (g_away) dispatch_semaphore_wait(g_front, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC));
    g_last = 0; g_t0 = 0; g_frames = 0; g_dev->draws = 0;            /* the time away is no frame */
}
#endif
static uint32_t present(device *d) {
    @autoreleasepool {
#if TARGET_OS_IPHONE
        wait_front();
#endif
        enc_end(d); cmd_begin(d);
        g_total_frames++;
        if (g_total_frames % 600 == 2 && getenv("PE2_LAYER_TRACE") && pe2_layer_trace) pe2_layer_trace(d->layer);   /* where the game's layer is */
        if (getenv("PE2_SHOT_DIR")) { int every = getenv("PE2_SHOT_EVERY") ? atoi(getenv("PE2_SHOT_EVERY")) : 300; if (every > 0 && g_total_frames % every == 0) dump_frame(d, g_total_frames); }
        if (pe2_present_surface && pe2_present_surface(d->layer, d->bb->parent->tex, d->cmd, 0)) goto shown;
        double w0 = CACurrentMediaTime();
#ifdef DAISY_TOUCH_CONTROLLER
        id<CAMetalDrawable> dr = daisy_next_drawable(d->layer);
#else
        id<CAMetalDrawable> dr = [d->layer nextDrawable];
#endif
        d->t_wait += CACurrentMediaTime() - w0;
        if (dr) {
            id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder];
            res *bt = d->bb->parent;
            uint32_t w = bt->w < dr.texture.width ? bt->w : (uint32_t)dr.texture.width, h = bt->h < dr.texture.height ? bt->h : (uint32_t)dr.texture.height;
            { static int said; if (!said++) fprintf(stderr, "d3d: present %ux%u format %lu -> drawable %lux%lu format %lu\n", bt->w, bt->h, (unsigned long)bt->tex.pixelFormat, (unsigned long)dr.texture.width, (unsigned long)dr.texture.height, (unsigned long)dr.texture.pixelFormat); }
            [be copyFromTexture:bt->tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
                      toTexture:dr.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
            [be endEncoding];
#if !TARGET_OS_SIMULATOR
            if (g_total_frames % 600 == 3 && getenv("PE2_LAYER_TRACE")) [dr addPresentedHandler:^(id<MTLDrawable> x) { fprintf(stderr, "d3d: drawable presented at %.3f (0 = never shown)\n", x.presentedTime); }];
#endif
#ifdef DAISY_TOUCH_CONTROLLER
            daisy_show(d->cmd, dr);
#else
            [d->cmd presentDrawable:dr];
#endif
        }
        shown:;
        dispatch_semaphore_t sem = d->inflight;
        double w1 = CACurrentMediaTime();
        dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
        d->t_wait += CACurrentMediaTime() - w1;
        [d->cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) { if (cb.status == MTLCommandBufferStatusError) { static int said; if (said++ < 3) fprintf(stderr, "d3d: frame command buffer failed: %s\n", cb.error.localizedDescription.UTF8String); } dispatch_semaphore_signal(sem); }];   /* a failed buffer drops its frame */
        d->ring_use[d->ring_idx] = d->submit;
        cmd_commit(d, 0);
        /* next frame's transient data goes to the next ring; wait if that ring is still in use */
        d->ring_idx = (d->ring_idx + 1) % 3; d->ring_off = 0;
        double w2 = CACurrentMediaTime();
        wait_for(d, d->ring_use[d->ring_idx]);
        d->t_wait += CACurrentMediaTime() - w2;
        cmd_begin(d);
        res_sweep(d);
        g_frames++;
        double now = CACurrentMediaTime();
        if (!g_t0) g_t0 = now;
        frame_time(d, now);
#ifdef DAISY_TOUCH_CONTROLLER
        daisy_frame_shown();
#endif
        if (now - g_t0 >= 5.0) { fprintf(stderr, "d3d: %.1f fps, %llu draws/frame\n", g_frames / (now - g_t0), d->draws / (g_frames ? g_frames : 1)); frame_report(now); g_frames = 0; d->draws = 0; g_t0 = now; }
        extern void pe2_pump_events(void); extern void pe2_autoclick_frame(uint64_t);
        pe2_autoclick_frame(g_total_frames);
        pe2_pump_events();
    }
    return D3D_OK;
}
COM(IDirect3DDevice9, Present, 5) { return present(g_dev); }
COM(D3DSwap, Present, 6) { return present(g_dev); }
COM(IDirect3DDevice9, GetBackBuffer, 5) { DEV; d->bb->ref++; PUTOBJ(a[4], d->bb->obj); return D3D_OK; }
COM(IDirect3DDevice9, Reset, 2) {
    @autoreleasepool { DEV; uint32_t ppv[14]; pp_in(ppv, P(a[1])); uint32_t *pp = ppv;
    fprintf(stderr, "d3d: Reset %ux%u fmt %u windowed %u\n", pp[0], pp[1], pp[2], pp[8]);
    cmd_commit(d, 1);
    memcpy(d->pp, pp, 56);
    cmd_begin(d);
    for (int i = 1; i < 4; i++) d->rt[i] = 0;
    make_backbuffer(d);
    state_defaults(d);
    set_default_viewport(d);
    return D3D_OK; }
}

/* ---------------- resource creation ---------------- */
static uint32_t out_obj(gp pp, res *r) { if (!r) return D3DERR_INVALIDCALL; PUTOBJ(pp, r->obj); return D3D_OK; }
COM(IDirect3DDevice9, CreateTexture, 9) { @autoreleasepool { DEV; TR("d3d: CreateTexture %ux%u lv %u usage %#x fmt %#x pool %u\n", a[1], a[2], a[3], a[4], a[5], a[6]); return out_obj(a[7], tex_create(d, K_TEX, a[1], a[2], 1, a[3], a[4], a[5], a[6])); } }
COM(IDirect3DDevice9, CreateVolumeTexture, 10) { @autoreleasepool { DEV; return out_obj(a[8], tex_create(d, K_VOL, a[1], a[2], a[3], a[4], a[5], a[6], a[7])); } }
COM(IDirect3DDevice9, CreateCubeTexture, 8) { @autoreleasepool { DEV; return out_obj(a[6], tex_create(d, K_CUBE, a[1], a[1], 1, a[2], a[3], a[4], a[5])); } }
COM(IDirect3DDevice9, CreateRenderTarget, 9) { @autoreleasepool { DEV; return out_obj(a[7], surf_create(d, a[1], a[2], a[3], 1)); } }
COM(IDirect3DDevice9, CreateDepthStencilSurface, 9) { @autoreleasepool { DEV; return out_obj(a[7], surf_create(d, a[1], a[2], a[3], 2)); } }
COM(IDirect3DDevice9, CreateOffscreenPlainSurface, 7) { @autoreleasepool { DEV; return out_obj(a[5], surf_create(d, a[1], a[2], a[3], 0)); } }
static res *buf_create(device *d, int kind, uint32_t len, uint32_t usage, uint32_t fmt_or_fvf, uint32_t pool) {
    res *b = res_new(kind);
    b->size = len ? len : 4; b->usage = usage; b->fvf = fmt_or_fvf; b->fmt = fmt_or_fvf; b->pool = pool;
    b->bk = bk_new(d, b->size);
    return b->bk ? b : 0;
}
COM(IDirect3DDevice9, CreateVertexBuffer, 7) { @autoreleasepool { DEV; return out_obj(a[5], buf_create(d, K_VB, a[1], a[2], a[3], a[4])); } }
COM(IDirect3DDevice9, CreateIndexBuffer, 7) { @autoreleasepool { DEV; return out_obj(a[5], buf_create(d, K_IB, a[1], a[2], a[3], a[4])); } }

#define BASETEX(I) \
    COM(I, SetLOD, 2) { return 0; } COM(I, GetLOD, 1) { return 0; } \
    COM(I, GetLevelCount, 1) { return R(a[0])->levels; } \
    COM(I, SetAutoGenFilterType, 2) { return D3D_OK; } COM(I, GetAutoGenFilterType, 1) { return 2; } \
    COM(I, GenerateMipSubLevels, 1) { @autoreleasepool { res *t = R(a[0]); device *d = g_dev; enc_end(d); cmd_begin(d); if (t->levels > 1) { id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder]; [be generateMipmapsForTexture:t->tex]; [be endEncoding]; } return 0; } }
BASETEX(D3DTexture) BASETEX(D3DCube) BASETEX(D3DVolTex)

static uint32_t lock_rect(res *t, uint32_t l, uint32_t face, gp lr, gp rect) {
    uint32_t pitch; device *d = g_dev;
    @autoreleasepool {
        uint8_t *p = lock_sub(d, t, l, face, &pitch, 0);
        if (rect) { int32_t *rc = P(rect); p += t->fi->block == 4 ? (rc[1] / 4) * pitch + (rc[0] / 4) * t->fi->bpp : rc[1] * pitch + rc[0] * t->fi->bpp; }
        uint32_t *o = P(lr); o[0] = pitch; PUTPTR(lr + sizeof(gp), p);   /* D3DLOCKED_RECT: pBits follows at pointer alignment */
        return D3D_OK;
    }
}
COM(D3DTexture, LockRect, 5) { res *t = R(a[0]); if (a[1] >= t->levels) return D3DERR_INVALIDCALL; t->locked_off = a[4]; return lock_rect(t, a[1], 0, a[2], a[3]); }
COM(D3DTexture, UnlockRect, 2) { @autoreleasepool { res *t = R(a[0]); if (!(t->locked_off & 0x10)) upload_sub(g_dev, t, a[1], 0); return D3D_OK; } }
COM(D3DTexture, AddDirtyRect, 2) { return D3D_OK; }
COM(D3DCube, LockRect, 6) { res *t = R(a[0]); t->locked_off = a[5]; return lock_rect(t, a[2], a[1], a[3], a[4]); }
COM(D3DCube, UnlockRect, 3) { @autoreleasepool { res *t = R(a[0]); if (!(t->locked_off & 0x10)) upload_sub(g_dev, t, a[2], a[1]); return D3D_OK; } }
COM(D3DCube, AddDirtyRect, 3) { return D3D_OK; }
COM(D3DVolTex, LockBox, 5) { @autoreleasepool { res *t = R(a[0]); uint32_t pitch, slice; uint8_t *p = lock_sub(g_dev, t, a[1], 0, &pitch, &slice); uint32_t *o = P(a[2]); o[0] = pitch; o[1] = slice; PUTPTR(A32(o + 2), p); return D3D_OK; } }
COM(D3DVolTex, UnlockBox, 2) { @autoreleasepool { upload_sub(g_dev, R(a[0]), a[1], 0); return D3D_OK; } }
COM(D3DVolTex, AddDirtyBox, 2) { return D3D_OK; }
COM(D3DVolume, LockBox, 4) { @autoreleasepool { res *s = R(a[0]); uint32_t pitch, slice; uint8_t *p = lock_sub(g_dev, s->parent, s->level, 0, &pitch, &slice); uint32_t *o = P(a[1]); o[0] = pitch; o[1] = slice; PUTPTR(A32(o + 2), p); return 0; } }
COM(D3DVolume, UnlockBox, 1) { @autoreleasepool { res *s = R(a[0]); upload_sub(g_dev, s->parent, s->level, 0); return 0; } }
COM(D3DSurface, LockRect, 4) { res *s = R(a[0]); s->locked_off = a[3]; return lock_rect(s->parent, s->level, s->face, a[1], a[2]); }
COM(D3DSurface, UnlockRect, 1) { @autoreleasepool { res *s = R(a[0]); if (!(s->locked_off & 0x10)) upload_sub(g_dev, s->parent, s->level, s->face); return 0; } }
static uint32_t buf_lock(res *b, uint32_t off, uint32_t len, gp pp, uint32_t flags) {
    device *d = g_dev;
    if (!b->bk) return D3DERR_INVALIDCALL;
    if (flags & 0x2000) {
        if (b->bk->last_use > atomic_load(&d->done)) { backing *nb = bk_new(d, b->size); if (nb) { bk_retire(d, b->bk); b->bk = nb; } }
    } else if (!(flags & 0x1000) && !(flags & 0x10)) {
        if (b->bk->last_use > atomic_load(&d->done)) wait_for(d, b->bk->last_use);
    }
    b->locked_off = flags;
#ifdef DAISY_IOS_D3D9
    if (!(flags & 0x10)) {
        /* Only dynamic and managed buffers promise that writes stay in the locked range. A length of 0 is the rest. */
        uint32_t lo = off < b->size ? off : b->size, hi = !len || len > b->size - lo ? b->size : lo + len;
        if (!(b->usage & 0x200) && b->pool != 1) { lo = 0; hi = b->size; }
        if (!b->locks || lo < b->lock_lo) b->lock_lo = lo;
        if (!b->locks || hi > b->lock_hi) b->lock_hi = hi;
        b->locks = 1;
    }
#endif
    PUTPTR(pp, b->bk->mem + off);
    return D3D_OK;
}
static uint32_t buf_unlock(res *b) {
#ifdef DAISY_IOS_D3D9
    if (b->locks) {
        double t0 = CACurrentMediaTime();
        memcpy((uint8_t *)b->bk->buf.contents + b->lock_lo, b->bk->mem + b->lock_lo, b->lock_hi - b->lock_lo); b->locks = 0;
        g_dev->t_upload += CACurrentMediaTime() - t0; g_dev->n_up++; g_dev->up_bytes += b->lock_hi - b->lock_lo;
    }
#endif
    return D3D_OK;
}
COM(D3DVB, Lock, 5) { return buf_lock(R(a[0]), a[1], a[2], a[3], a[4]); }
COM(D3DVB, Unlock, 1) { return buf_unlock(R(a[0])); }
COM(D3DVB, GetDesc, 2) { res *b = R(a[0]); uint32_t *o = P(a[1]); o[0] = 0; o[1] = 6; o[2] = b->usage; o[3] = b->pool; o[4] = b->size; o[5] = b->fvf; return 0; }
COM(D3DIB, Lock, 5) { return buf_lock(R(a[0]), a[1], a[2], a[3], a[4]); }
COM(D3DIB, Unlock, 1) { return buf_unlock(R(a[0])); }
COM(D3DIB, GetDesc, 2) { res *b = R(a[0]); uint32_t *o = P(a[1]); o[0] = b->fmt; o[1] = 7; o[2] = b->usage; o[3] = b->pool; o[4] = b->size; return 0; }

/* ---------------- copies ---------------- */
static void blit_copy(device *d, res *src, const int32_t *sr, res *dst, const int32_t *dr) {
    res *st = src->parent, *dt = dst->parent;
    uint32_t sx = sr ? sr[0] : 0, sy = sr ? sr[1] : 0, w = sr ? sr[2] - sr[0] : src->w, h = sr ? sr[3] - sr[1] : src->h;
    uint32_t dx = dr ? dr[0] : 0, dy = dr ? dr[1] : 0;
    if (dr && ((uint32_t)(dr[2] - dr[0]) != w || (uint32_t)(dr[3] - dr[1]) != h)) {
        static int warned; if (!warned++) fprintf(stderr, "d3d: scaled StretchRect copies unscaled (first %ux%u -> %dx%d)\n", w, h, dr[2] - dr[0], dr[3] - dr[1]);
        if ((uint32_t)(dr[2] - dr[0]) < w) w = dr[2] - dr[0];
        if ((uint32_t)(dr[3] - dr[1]) < h) h = dr[3] - dr[1];
    }
    if (!sr && !dr && (src->w != dst->w || src->h != dst->h)) { w = src->w < dst->w ? src->w : dst->w; h = src->h < dst->h ? src->h : dst->h; }
    if (st->fi->mtl != dt->fi->mtl) { static int warned2; if (!warned2++) fprintf(stderr, "d3d: copy between formats %#x -> %#x skipped\n", st->fmt, dt->fmt); return; }
    if (sx + w > src->w) w = src->w - sx; if (sy + h > src->h) h = src->h - sy;
    if (dx + w > dst->w) w = dst->w - dx; if (dy + h > dst->h) h = dst->h - dy;
    enc_end(d); cmd_begin(d);
    id<MTLBlitCommandEncoder> be = [d->cmd blitCommandEncoder];
    [be copyFromTexture:st->tex sourceSlice:src->face sourceLevel:src->level sourceOrigin:MTLOriginMake(sx, sy, 0) sourceSize:MTLSizeMake(w, h, 1)
              toTexture:dt->tex destinationSlice:dst->face destinationLevel:dst->level destinationOrigin:MTLOriginMake(dx, dy, 0)];
    [be endEncoding];
    dt->gpu_dirty = 1;
}
COM(IDirect3DDevice9, StretchRect, 6) { @autoreleasepool { DEV; blit_copy(d, R(a[1]), a[2] ? P(a[2]) : 0, R(a[3]), a[4] ? P(a[4]) : 0); return 0; } }
COM(IDirect3DDevice9, UpdateSurface, 5) {
    @autoreleasepool { DEV; res *s = R(a[1]), *t = R(a[3]);
    uint32_t sp, dp; uint8_t *sm = lock_sub(d, s->parent, s->level, s->face, &sp, 0), *dm = lock_sub(d, t->parent, t->level, t->face, &dp, 0);
    uint32_t rows = s->fi->block == 4 ? (s->h + 3) / 4 : s->h;
    for (uint32_t y = 0; y < rows; y++) memcpy(dm + y * dp, sm + y * sp, sp < dp ? sp : dp);
    upload_sub(d, t->parent, t->level, t->face); return 0; }
}
COM(IDirect3DDevice9, UpdateTexture, 3) {
    @autoreleasepool { DEV; res *s = R(a[1]), *t = R(a[2]);
    for (uint32_t f = 0; f < t->faces; f++) for (uint32_t l = 0; l < t->levels && l < s->levels; l++) {
        uint32_t sp, dp, sl, dl; uint8_t *sm = lock_sub(d, s, l, f, &sp, &sl), *dm = lock_sub(d, t, l, f, &dp, &dl);
        memcpy(dm, sm, sl < dl ? sl : dl); upload_sub(d, t, l, f);
    }
    return 0; }
}
COM(IDirect3DDevice9, GetRenderTargetData, 3) {
    @autoreleasepool { DEV; res *s = R(a[1]), *t = R(a[2]);
    uint32_t sp, dp; s->parent->gpu_dirty = 1; uint8_t *sm = lock_sub(d, s->parent, s->level, s->face, &sp, 0), *dm = lock_sub(d, t->parent, t->level, t->face, &dp, 0);
    for (uint32_t y = 0; y < s->h; y++) memcpy(dm + y * dp, sm + y * sp, sp < dp ? sp : dp);
    return 0; }
}
COM(IDirect3DDevice9, GetFrontBufferData, 3) { return D3D_OK; }
COM(IDirect3DDevice9, ColorFill, 4) {
    @autoreleasepool { DEV; res *s = R(a[1]); uint32_t c = a[3];
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = s->parent->tex; rp.colorAttachments[0].level = s->level; rp.colorAttachments[0].slice = s->face;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, (c >> 24) / 255.0);
    enc_end(d); cmd_begin(d);
    id<MTLRenderCommandEncoder> e = [d->cmd renderCommandEncoderWithDescriptor:rp]; [e endEncoding];
    s->parent->gpu_dirty = 1; return 0; }
}

/* ---------------- targets and passes ---------------- */
COM(IDirect3DDevice9, SetRenderTarget, 3) {
    DEV; if (a[1] > 3) return D3DERR_INVALIDCALL;
    res *s = R(a[2]);
    if (!s && a[1] == 0) return D3DERR_INVALIDCALL;
    if (d->rt[a[1]] != s) { enc_end(d); d->rt[a[1]] = s; }
    if (a[1] == 0) set_default_viewport(d);
    { extern uint64_t pe2_frame_no(void); static long dl = -2; if (dl == -2) dl = getenv("PE2_DRAWLOG_FRAME") ? atol(getenv("PE2_DRAWLOG_FRAME")) : -1;
      if (dl >= 0 && pe2_frame_no() == (uint64_t)dl) fprintf(stderr, "setrt: %u -> %s %ux%u\n", a[1], s ? (s == d->bb ? "BB" : "offscreen") : "none", s ? s->w : 0, s ? s->h : 0); }
    return D3D_OK;
}
COM(IDirect3DDevice9, GetRenderTarget, 3) { DEV; res *s = a[1] < 4 ? d->rt[a[1]] : 0; if (!s) return 0x8876086Cu; s->ref++; PUTOBJ(a[2], s->obj); return 0; }
COM(IDirect3DDevice9, SetDepthStencilSurface, 2) { DEV; res *s = R(a[1]); if (d->ds != s) { enc_end(d); d->ds = s; } return 0; }
COM(IDirect3DDevice9, GetDepthStencilSurface, 2) { DEV; if (!d->ds) { *(uint32_t *)P(a[1]) = 0; return 0x8876086Cu; } d->ds->ref++; PUTOBJ(a[1], d->ds->obj); return 0; }
void begin_pass(device *d) {
    if (d->enc) return;
    cmd_begin(d);
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    for (int i = 0; i < 4; i++) {
        res *s = d->rt[i]; if (!s) continue;
        rp.colorAttachments[i].texture = s->parent->tex; rp.colorAttachments[i].level = s->level; rp.colorAttachments[i].slice = s->face;
        rp.colorAttachments[i].storeAction = MTLStoreActionStore;
        if (d->clear_flags & 1) { rp.colorAttachments[i].loadAction = MTLLoadActionClear; rp.colorAttachments[i].clearColor = MTLClearColorMake(d->clear_color[0], d->clear_color[1], d->clear_color[2], d->clear_color[3]); }
        else rp.colorAttachments[i].loadAction = MTLLoadActionLoad;
        s->parent->gpu_dirty = 1;
    }
    res *ds = d->ds;
    if (ds && ds->w >= d->rt[0]->w && ds->h >= d->rt[0]->h) {
        rp.depthAttachment.texture = ds->parent->tex; rp.depthAttachment.storeAction = MTLStoreActionStore;
        if (d->clear_flags & 2) { rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = d->clear_z; }
        else rp.depthAttachment.loadAction = MTLLoadActionLoad;
        if (ds->fi->stencil) {
            rp.stencilAttachment.texture = ds->parent->tex; rp.stencilAttachment.storeAction = MTLStoreActionStore;
            if (d->clear_flags & 4) { rp.stencilAttachment.loadAction = MTLLoadActionClear; rp.stencilAttachment.clearStencil = d->clear_stencil; }
            else rp.stencilAttachment.loadAction = MTLLoadActionLoad;
        }
    }
    d->clear_flags = 0;
    d->enc = [[d->cmd renderCommandEncoderWithDescriptor:rp] retain]; d->enc_serial++; d->n_pass++;
}
COM(IDirect3DDevice9, Clear, 7) {
    @autoreleasepool { DEV;
    uint32_t flags = a[3], c = a[4];
    if (!d->ds) flags &= 1; else if (!d->ds->fi->stencil) flags &= 3;
    enc_end(d);
    d->clear_flags |= flags & 7;
    if (flags & 1) { d->clear_color[0] = ((c >> 16) & 255) / 255.0f; d->clear_color[1] = ((c >> 8) & 255) / 255.0f; d->clear_color[2] = (c & 255) / 255.0f; d->clear_color[3] = (c >> 24) / 255.0f; }
    if (flags & 2) d->clear_z = f_of(a[5]);
    if (flags & 4) d->clear_stencil = a[6];
    if (a[1]) { static int w; if (!w++) fprintf(stderr, "d3d: Clear with %u rects treated as a full clear\n", a[1]); }
    { extern uint64_t pe2_frame_no(void); static long dl = -2; if (dl == -2) dl = getenv("PE2_DRAWLOG_FRAME") ? atol(getenv("PE2_DRAWLOG_FRAME")) : -1;
      if (dl >= 0 && pe2_frame_no() == (uint64_t)dl) fprintf(stderr, "clear: flags %u color %08x rt %s %ux%u\n", a[3], c, d->rt[0] == d->bb ? "BB" : "offscreen", d->rt[0]->w, d->rt[0]->h); }
    begin_pass(d);
    return D3D_OK; }
}

COM(D3DQuery, Issue, 2) { res *r = R(a[0]); if (a[1] & 1) { r->qsubmit = g_dev->submit; r->qissued = 1; } return 0; }
COM(D3DQuery, GetData, 4) {
    @autoreleasepool { res *r = R(a[0]); device *d = g_dev;
    if (!r->qissued) { if (a[1] && a[2] >= 4) *(uint32_t *)P(a[1]) = r->qtype == 8 ? 1 : 0; return 0; }
    if (atomic_load(&d->done) < r->qsubmit) {
        if (d->cmd && r->qsubmit == d->submit) { cmd_commit(d, 0); cmd_begin(d); }
        return S_FALSE;
    }
    if (a[1] && a[2] >= 4) *(uint32_t *)P(a[1]) = r->qtype == 8 ? 1 : 100000;
    return D3D_OK; }
}
