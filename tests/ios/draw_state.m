// A draw leaves out whatever the encoder already has. The picture must be the one full state on every draw gives.
// Usage: draw_state check <seeds> | draw_state time. The renderer source is included for its static state.
#define DAISY_IOS_D3D9 1
#ifndef DRAW_SOURCE
#define DRAW_SOURCE "../../runtime/d3d9_draw.m"
#endif
#include DRAW_SOURCE
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>

const char *pe2_root;
uint8_t *pe2_mem;
device *g_dev;
uint64_t pe2_frame_no(void) { return 0; }
float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

enum { W = 64, H = 64 };
static uint32_t next_obj = 64;
static res *thing(int kind) {
    res *r = calloc(1, sizeof *r); r->kind = kind; r->obj = next_obj; next_obj += 64;
    uint64_t p = (uint64_t)(uintptr_t)r; memcpy((uint32_t *)P(r->obj) + CO_RES, &p, 8);
    return r;
}
void begin_pass(device *d) {
    if (d->enc) return;
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = d->rt[0]->parent->tex; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].loadAction = d->clear_flags ? MTLLoadActionClear : MTLLoadActionLoad; d->clear_flags = 0;
    d->enc = [[d->cmd renderCommandEncoderWithDescriptor:rp] retain];
#ifndef OLD
    d->enc_serial++;
#endif
}

#define V(n) (0x90E40000u | (n))
#define C(n) (0xA0E40000u | (n))
#define T(n) (0x80E40000u | (n))
#define VS_HEAD 0xFFFE0300, 0x0200001F, 0x80000000, 0x900F0000, 0x0200001F, 0x80000005, 0x900F0001, \
                0x0200001F, 0x80000000, 0xE00F0000, 0x0200001F, 0x80000005, 0xE00F0001, \
                0x04000004, 0xE00F0000, V(0), C(0), C(1)          /* o0 = v0 * c0 + c1 */
#define PS_HEAD 0xFFFF0300, 0x0200001F, 0x80000005, 0x900F0000
static uint32_t VS1[] = {VS_HEAD, 0x02000001, 0xE00F0001, V(1), 0x0000FFFF};
static uint32_t VS2[] = {VS_HEAD, 0x03000002, 0xE00F0001, V(1), C(200), 0x0000FFFF};    /* reads a high constant */
static uint32_t PS1[] = {PS_HEAD, 0x03000005, 0x800F0800, V(0), C(0), 0x0000FFFF};
static uint32_t PS2[] = {PS_HEAD, 0x0200001F, 0x90000000, 0xA00F0800, 0x03000042, 0x800F0000, V(0), 0xA0E40800,
                         0x04000004, 0x800F0800, T(0), C(100), C(2), 0x0000FFFF};
static res *shader(uint32_t *code, uint32_t n, int kind) {
    static uint32_t id; char err[256] = "";
    res *r = thing(kind); r->code = code; r->ncode = n; r->sh_id = ++id;
    assert(!shader_info(code, n, &r->info, err, sizeof err));
    return r;
}
static res *buffer(device *d, int kind, uint32_t size) {
    res *r = thing(kind); r->size = size; r->fmt = 101; r->bk = calloc(1, sizeof *r->bk);
    r->bk->buf = [d->dev newBufferWithLength:size options:MTLResourceStorageModeShared]; r->bk->mem = r->bk->buf.contents;
    return r;
}
static id<MTLTexture> texture(device *d, int w, int h) {
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModeShared;
    return [d->dev newTextureWithDescriptor:td];
}

static uint32_t rnd_state;
static uint32_t rnd(uint32_t n) { rnd_state ^= rnd_state << 13; rnd_state ^= rnd_state >> 17; rnd_state ^= rnd_state << 5; return rnd_state % n; }
static float unit(void) { return rnd(1000) / 999.0f; }

static device *d; static res *vs[2], *ps[2], *vb[2], *ib, *tex[3];
static void reset(void) {
    dstate *s = &d->s; memset(s, 0, sizeof *s);
    s->rs[14] = 1; s->rs[8] = 3; s->rs[19] = 2; s->rs[20] = 1; s->rs[22] = 1; s->rs[23] = 8; s->rs[25] = 8; s->rs[136] = 1; s->rs[168] = 15; s->rs[171] = 1;
    s->vp[2] = W; s->vp[3] = H; s->vpz[1] = 1; s->fvf = 0x102;       /* XYZ, one 2D texture coordinate */
    s->vs = vs[0]->obj; s->ps = ps[0]->obj; s->stream[0] = vb[0]->obj; s->stream_stride[0] = 20; s->indices = ib->obj;
    for (int i = 0; i < 4; i++) s->vsf[0][i] = s->psf[0][i] = s->psf[100][i] = 1;
    for (int i = 0; i < 16; i++) { s->samp[i][1] = s->samp[i][2] = 1; s->samp[i][5] = s->samp[i][6] = 1; s->tex[i] = 0; }
    for (size_t m = 0; m < sizeof s->xf / sizeof s->xf[0]; m++) for (int i = 0; i < 4; i++) s->xf[m][5 * i] = 1;
    s->tex[0] = tex[0]->obj;
}
static void change(void) {
    dstate *s = &d->s;
    switch (rnd(17)) {
    case 0: if (s->ps) s->vs = vs[rnd(2)]->obj; break;
    case 1: s->ps = rnd(5) ? ps[rnd(2)]->obj : 0; s->vs = s->ps ? vs[rnd(2)]->obj : 0; s->tss[0][1] = 2; s->tss[0][2] = 2; break;
    case 2: for (int i = 0; i < 2; i++) { s->vsf[0][i] = .2f + unit(); s->vsf[1][i] = unit() - .5f; } break;
    case 3: s->vsf[200][rnd(4)] = unit(); break;
    case 4: s->psf[rnd(2) ? 0 : 100][rnd(4)] = unit(); break;
    case 5: s->psf[2][rnd(4)] = unit() / 2; break;
    case 6: s->tex[0] = rnd(4) ? tex[rnd(3)]->obj : 0; break;
    case 7: s->samp[0][1] = 1 + rnd(3); s->samp[0][5] = s->samp[0][6] = 1 + rnd(2); break;
    case 8: s->rs[27] = rnd(2); s->rs[19] = 1 + rnd(8); s->rs[20] = 1 + rnd(8); break;
    case 9: s->rs[22] = 1 + rnd(3); break;
    case 10: s->rs[174] = rnd(2); s->scissor[0] = rnd(W); s->scissor[1] = rnd(H); s->scissor[2] = rnd(W); s->scissor[3] = rnd(H); break;   /* may be empty */
    case 11: s->vp[0] = rnd(W / 2); s->vp[1] = rnd(H / 2); s->vp[2] = rnd(3) ? 8 + rnd(W / 2) : 0; s->vp[3] = 8 + rnd(H / 2); break;
    case 12: s->rs[15] = rnd(2); s->rs[24] = rnd(256); s->rs[25] = 1 + rnd(8); break;
    case 13: s->rs[168] = rnd(16); s->rs[193] = rnd_state; break;
    case 14: s->stream[0] = vb[rnd(2)]->obj; s->stream_off[0] = 20 * rnd(8); break;
    case 15: s->rs[194] = rnd(2); break;
    default: [d->enc endEncoding]; [d->enc release]; d->enc = nil;    /* a new encoder has none of it */
    }
}
static void run(uint32_t seed, int full, uint8_t *out) {
    @autoreleasepool {
        rnd_state = seed * 2654435761u | 1; d->ring_off = 0;
        d->cmd = [[d->q commandBuffer] retain]; d->clear_flags = 1; reset();
        for (int n = 0; n < 60; n++) {
            for (uint32_t c = rnd(4); c; c--) change();
#ifndef OLD
            if (full) on.serial = 0;
#endif
            float up[3][5]; for (int i = 0; i < 3; i++) { up[i][0] = 2 * unit() - 1; up[i][1] = 2 * unit() - 1; up[i][2] = .5f; up[i][3] = unit(); up[i][4] = unit(); }
            uint32_t tris = 1 + rnd(4);
            switch (rnd(4)) {
            case 0: draw_common(d, 4, tris, 0, rnd(20), 0, 0, 0, 0, 0, 0, 0); break;
            case 1: draw_common(d, 4, 1, 0, 0, 0, 0, 0, up, 20, 0, 0); break;
            case 2: draw_common(d, 6, tris, 1, 0, 0, 0, rnd(30), 0, 0, 0, 0); break;
            default: draw_common(d, 4, tris, 1, rnd(2) ? rnd(20) : (uint32_t)-(int)rnd(4), 0, 0, rnd(30), 0, 0, 0, 0);   /* the base is signed */
            }
        }
        begin_pass(d); [d->enc endEncoding]; [d->enc release]; d->enc = nil;
        [d->cmd commit]; [d->cmd waitUntilCompleted];
        assert(d->cmd.status == MTLCommandBufferStatusCompleted); [d->cmd release]; d->cmd = nil;
        [d->rt[0]->parent->tex getBytes:out bytesPerRow:W * 4 fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0];
    }
}

int main(int argc, char **argv) {
    assert(argc > 1);
    pe2_mem = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    @autoreleasepool {
        g_dev = d = calloc(1, sizeof *d);
        d->dev = MTLCreateSystemDefaultDevice(); d->q = [d->dev newCommandQueue];
        d->libs = [NSMutableDictionary new]; d->pipes = [NSMutableDictionary new]; d->dss = [NSMutableDictionary new]; d->samplers = [NSMutableDictionary new];
        for (int i = 0; i < 3; i++) d->ring[i] = [d->dev newBufferWithLength:32 << 20 options:MTLResourceStorageModeShared];
        static const fmtinfo argb8 = {.d3d = 21, .mtl = MTLPixelFormatBGRA8Unorm, .bpp = 4};
        res *target = thing(K_TEX), *surf = thing(K_SURF); target->fi = surf->fi = &argb8; target->tex = target->view = texture(d, W, H);
        surf->parent = target; surf->w = W; surf->h = H; d->rt[0] = surf;
        vs[0] = shader(VS1, sizeof VS1 / 4, K_VS); vs[1] = shader(VS2, sizeof VS2 / 4, K_VS);
        ps[0] = shader(PS1, sizeof PS1 / 4, K_PS); ps[1] = shader(PS2, sizeof PS2 / 4, K_PS);
        rnd_state = 7;
        for (int b = 0; b < 2; b++) {
            vb[b] = buffer(d, K_VB, 20 * 2048); float *v = (float *)vb[b]->bk->mem;
            for (int i = 0; i < 2048; i++, v += 5) { v[0] = 2 * unit() - 1; v[1] = 2 * unit() - 1; v[2] = unit(); v[3] = 2 * unit(); v[4] = 2 * unit(); }
        }
        ib = buffer(d, K_IB, 2 * 3072); for (int i = 0; i < 3072; i++) ((uint16_t *)ib->bk->mem)[i] = 4 + rnd(40);
        for (int t = 0; t < 3; t++) {
            uint32_t px[64]; for (int i = 0; i < 64; i++) px[i] = rnd(0xffffff) * 257;
            tex[t] = thing(K_TEX); tex[t]->fi = &argb8; tex[t]->levels = 1; tex[t]->tex = tex[t]->view = texture(d, 8, 8);
            [tex[t]->tex replaceRegion:MTLRegionMake2D(0, 0, 8, 8) mipmapLevel:0 withBytes:px bytesPerRow:32];
        }

        if (!strcmp(argv[1], "check")) {
            static uint8_t a[W * H * 4], b[W * H * 4]; int blank = 0, seeds = atoi(argv[2]);
            for (int i = 1; i <= seeds; i++) {
                run(i, 1, a); run(i, 0, b);
                if (memcmp(a, b, sizeof a)) { printf("seed %d differs\n", i); return 1; }
                int any = 0; for (size_t p = 0; p < sizeof a; p++) any |= a[p]; blank += !any;
            }
            assert(blank < seeds / 4);
            printf("%d scenes identical (%d blank)\n", seeds, blank);
        } else {                                          /* what a game does between most draws: move something, change a texture */
            double best = 1e9;
            for (int pass = 0; pass < 25; pass++) @autoreleasepool {
                reset(); d->s.ps = ps[1]->obj; d->ring_off = 0; d->ring_idx = 0; d->cmd = [[d->q commandBuffer] retain]; d->clear_flags = 1;
                double t0 = CACurrentMediaTime();
                for (int i = 0; i < 4000; i++) { d->s.vsf[1][0] = i / 4000.0f; if (!(i & 3)) d->s.tex[0] = tex[i / 4 % 3]->obj; draw_common(d, 4, 300, 1, 0, 0, 0, 0, 0, 0, 0, 0); }
                double t = CACurrentMediaTime() - t0; if (t < best) best = t;
                [d->enc endEncoding]; [d->enc release]; d->enc = nil; [d->cmd commit]; [d->cmd waitUntilCompleted]; [d->cmd release]; d->cmd = nil;
            }
            printf("4000 draws: %.2f ms\n", 1e3 * best);
        }
    }
    return 0;
}
