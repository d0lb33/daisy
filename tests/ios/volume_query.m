// A volume filled one slice at a time keeps every slice, and an occlusion query counts the pixels drawn while it was open.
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
static uint32_t *out, *box;
static device *d;
static id<MTLRenderPipelineState> pipe_;

static uint32_t lock(uint32_t t, int l, int x0, int y0, int x1, int y1, int z0, int z1, uint32_t flags) {
    uint32_t b[] = {x0, y0, x1, y1, z0, z1}; memcpy(box, b, sizeof b);
    return CALL(D3DVolTex, LockBox, t, l, A32(out), A32(box), flags);
}
static uint32_t texel(uint32_t t, int x, int y, int z) {            /* what the GPU has */
    id<MTLBuffer> b = [d->dev newBufferWithLength:4 options:MTLResourceStorageModeShared];
    enc_end(d); cmd_begin(d);
    id<MTLBlitCommandEncoder> e = [d->cmd blitCommandEncoder];
    [e copyFromTexture:R(t)->tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(x, y, z) sourceSize:MTLSizeMake(1, 1, 1)
              toBuffer:b destinationOffset:0 destinationBytesPerRow:256 destinationBytesPerImage:256];
    [e endEncoding]; cmd_commit(d, 1); cmd_begin(d);
    uint32_t v = *(uint32_t *)b.contents; [b release]; return v;
}
static void volumes(void) {
    enum { N = 8 };
    uint32_t a[10] = {d->obj, N, N, N, 1, 0, 21, 1, A32(out), 0};
    assert(!n_IDirect3DDevice9_CreateVolumeTexture(a)); uint32_t t = out[0];
    for (int z = 0; z < N; z++) {                                   /* as Source fills its colour tables */
        assert(!lock(t, 0, 0, 0, N, N, z, z + 1, 0));
        assert(out[0] == 4 * N && out[1] == 4 * N * N);
        uint32_t *p = P(out[2]); for (int i = 0; i < N * N; i++) p[i] = z << 16 | (i / N) << 8 | i % N;
        assert(!CALL(D3DVolTex, UnlockBox, t, 0));
    }
    for (int z = 0; z < N; z++) assert(texel(t, 3, 5, z) == (z << 16 | 5 << 8 | 3));
    assert(!lock(t, 0, 2, 1, 4, 3, 6, 7, 0)); *(uint32_t *)P(out[2]) = 0xabcdef; CALL(D3DVolTex, UnlockBox, t, 0);   /* a corner inside */
    assert(texel(t, 2, 1, 6) == 0xabcdef && texel(t, 3, 1, 6) == (6 << 16 | 1 << 8 | 3));
    assert(!CALL(D3DVolTex, LockBox, t, 0, A32(out), 0, 0x10)); assert(((uint32_t *)P(out[2]))[N * N + 1] == (1 << 16 | 1));
    uint32_t before = d->n_up; CALL(D3DVolTex, UnlockBox, t, 0); assert(d->n_up == before);                            /* read only */
    assert(lock(t, 0, 0, 0, N, N, 7, 9, 0) == D3DERR_INVALIDCALL && lock(t, 0, 0, 0, N, N, 3, 3, 0) == D3DERR_INVALIDCALL);
    assert(lock(t, 1, 0, 0, 1, 1, 0, 1, 0) == D3DERR_INVALIDCALL);
}

static void draw(int w, int h) {
    begin_pass(d);
    [d->enc setRenderPipelineState:pipe_]; [d->enc setScissorRect:(MTLScissorRect){0, 0, w, h}];
    [d->enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}
static uint32_t query(void) { assert(!CALL(IDirect3DDevice9, CreateQuery, d->obj, 9, A32(out))); return out[0]; }
static void begin(uint32_t q) { assert(!CALL(D3DQuery, Issue, q, 2)); }
static void end(uint32_t q) { assert(!CALL(D3DQuery, Issue, q, 1)); }
static uint32_t pixels(uint32_t q) {
    uint32_t r; while ((r = CALL(D3DQuery, GetData, q, A32(out), 4, 1)) == S_FALSE) usleep(50);
    assert(!r); return out[0];
}
static void queries(void) {
    NSError *e = nil;
    id<MTLLibrary> lib = [d->dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;"
        "vertex float4 v(uint i [[vertex_id]]) { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); } fragment float4 f() { return 1; }" options:nil error:&e];
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = [lib newFunctionWithName:@"v"]; pd.fragmentFunction = [lib newFunctionWithName:@"f"];
    pd.colorAttachments[0].pixelFormat = d->rt[0]->parent->tex.pixelFormat;
    if (d->ds) { pd.depthAttachmentPixelFormat = d->ds->parent->tex.pixelFormat; if (d->ds->fi->stencil) pd.stencilAttachmentPixelFormat = d->ds->parent->tex.pixelFormat; }
    pipe_ = [d->dev newRenderPipelineStateWithDescriptor:pd error:&e]; assert(pipe_);

    draw(64, 64);                                                   /* a pass from before there were queries */
    uint32_t a = query(), b = query(), c = query();
    begin(a); assert(CALL(D3DQuery, GetData, a, A32(out), 4, 0) == S_FALSE); draw(10, 10); end(a);
    draw(64, 64);                                                   /* outside every query */
    begin(b); end(b);                                               /* nothing drawn */
    assert(pixels(a) == 100 && pixels(b) == 0);
    begin(a); draw(5, 4); begin(b); draw(3, 3); end(a); draw(2, 2); end(b);    /* overlapping */
    begin(c); draw(8, 8); enc_end(d); draw(8, 1); cmd_commit(d, 0); cmd_begin(d); draw(1, 1); end(c);   /* over passes and command buffers */
    assert(pixels(a) == 29 && pixels(b) == 13 && pixels(c) == 73);
    begin(a); begin(a); draw(7, 1); end(a); assert(pixels(a) == 7 && !d->vis_open);    /* begun again: starts over */
    for (int i = 0; i < 3 * VIS_N / 2; i++) { begin(b); draw(1, 2); end(b); if (i % 500 == 499) { assert(pixels(b) == 2); } }     /* round the ring */
    assert(pixels(b) == 2 && pixels(a) == 100000);                 /* too old to know: visible */
}

int main(void) {
    @autoreleasepool {
        pe2_mem = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0); assert(pe2_mem != MAP_FAILED);
        out = lo_alloc(64, 1); box = lo_alloc(64, 1);
        d = g_dev = calloc(1, sizeof *d); d->dev = MTLCreateSystemDefaultDevice(); d->q = [d->dev newCommandQueue];
        d->layer = [[CAMetalLayer layer] retain]; d->obj = LO32(com_new(com_vtable("IDirect3DDevice9", DEV_M, 119), 16));
        d->pp[0] = d->pp[1] = 64; d->pp[2] = 21; d->pp[8] = 1; d->pp[9] = 1; d->pp[10] = 75;
        cmd_begin(d); make_backbuffer(d); state_defaults(d);
        volumes(); queries();
        puts("volumes and pixel counts ok");
    }
    return 0;
}
