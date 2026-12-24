// What a program sees when clears wait for the next pass, a staging resource is written while the GPU still reads it, a query is asked
// over and over, and the memory of a discarded buffer comes back.
#include "../../w64/d3d11.m"
#undef NDEBUG
id<MTLFence> pe2_present_fence; uint64_t w64_memory_limit(void) { return 0; }
static void unused(void) {}
void *w64_native_fn(const char *dll, const char *name) { return unused; }
void *w64_trace_method(const char *i, const char *m, void *f) { return f; }
#include <assert.h>
#define CTX(n, ...) w_ID3D11DeviceContext_##n(0, __VA_ARGS__)
enum { N = 16, RGBA = 28, SRGB = 29, TYPELESS = 27, DEPTH = 40 };
static obj *tex(uint32_t fmt, uint32_t arr, uint32_t usage, uint32_t bind) { obj *o = 0; assert(!mktex(2, N, N, 1, 1, arr, fmt, 1, usage, bind, usage == 3 ? 0x30000 : 0, 0, 0, &o) && o); return o; }
static obj *rtv(obj *t, uint32_t fmt, uint32_t slice) { obj *v = 0; uint32_t d[5] = {fmt, 5, 0, slice, 1}; assert(!w_ID3D11Device_CreateRenderTargetView(0, t, d, &v) && v); return v; }
static uint32_t at(obj *t, uint32_t slice) { obj *s = tex(t->fmt, 1, 3, 0); CTX(CopySubresourceRegion, s, 0, 0, 0, 0, t, slice, 0); uint64_t m[2]; assert(!CTX(Map, s, 0, 1, 0, m)); return *(uint32_t *)m[0]; }
static void clear(obj *v, float r) { float c[4] = {r, 0, 0, 1}; CTX(ClearRenderTargetView, v, c); }
static void pass(obj *v, obj *d) { CTX(OMSetRenderTargets, 1, &v, d); assert(renc() && !nclr); end_enc(); }
int main(void) { @autoreleasepool {
    setenv("W64_SHADERS", "/nonexistent", 1); g_dev = MTLCreateSystemDefaultDevice(); g_q = [g_dev newCommandQueue]; g_vis = [g_dev newBufferWithLength:65536 options:MTLResourceStorageModeShared];
    obj *a = tex(RGBA, 2, 0, 0x28), *b = tex(RGBA, 1, 0, 0x28), *a0 = rtv(a, RGBA, 0), *a1 = rtv(a, RGBA, 1), *b0 = rtv(b, RGBA, 0), *z = tex(DEPTH, 1, 0, 0x40), *zv = 0;
    uint32_t dd[6] = {DEPTH, 3}; assert(!w_ID3D11Device_CreateDepthStencilView(0, z, dd, &zv) && zv);
    /* the pass that draws next takes them */
    clear(a0, 1); CTX(ClearDepthStencilView, zv, 1, 0.5f, 0); assert(nclr == 2 && !g_cb); pass(a0, zv); assert(at(a, 0) == 0xff0000ff);
    float half = 0.5f; assert(at(z, 0) == *(uint32_t *)&half);
    /* a pass on something else, the other slice included, leaves them as they were asked for */
    clear(a1, 1); clear(b0, 0); pass(b0, 0); assert(at(a, 1) == 0xff0000ff && at(b, 0) == 0xff000000);
    clear(a1, 0); pass(a0, 0); assert(at(a, 1) == 0xff000000 && at(a, 0) == 0xff0000ff);
    /* the last clear counts; one that nothing draws after still happens before a copy and before the commands go out */
    clear(b0, 1); clear(b0, 0); clear(b0, 1); pass(b0, 0); assert(at(b, 0) == 0xff0000ff);
    clear(b0, 0); assert(at(b, 0) == 0xff000000); clear(b0, 1); flush(1); assert(!nclr && at(b, 0) == 0xff0000ff);
    /* the same image through another view, which must not swap the order */
    obj *t = tex(TYPELESS, 1, 0, 0x28), *t0 = rtv(t, RGBA, 0), *t1 = rtv(t, SRGB, 0); clear(t0, 1); clear(t1, 0); pass(t0, 0); assert(at(t, 0) == 0xff000000);
    for (int i = 0; i < 40; i++) clear(i & 1 ? a0 : b0, 1); assert(nclr <= 16); pass(a0, 0); assert(at(b, 0) == 0xff0000ff);
    puts("clears ok");

    /* a staging texture written again while the first upload still waits: no wait, and both uploads arrive */
    obj *s = tex(RGBA, 1, 3, 0); uint64_t m[2]; assert(!CTX(Map, s, 0, 2, 0, m)); uint32_t *p = (uint32_t *)m[0]; for (int i = 0; i < N * N; i++) p[i] = 0x11111111; p[1] = 0x33333333;
    flush(1); CTX(CopyResource, b, s); id<MTLCommandBuffer> open = g_cb; assert(open); assert(!CTX(Map, s, 0, 2, 0, m)); assert(g_cb == open);
    assert(((uint32_t *)m[0])[1] == 0x33333333); *(uint32_t *)m[0] = 0x22222222; CTX(CopySubresourceRegion, a, 0, 0, 0, 0, s, 0, 0); assert(at(b, 0) == 0x11111111 && at(a, 0) == 0x22222222);
    /* nothing reads it any more: the same memory again. After the GPU wrote it, writing waits for that */
    flush(1); assert(!CTX(Map, s, 0, 2, 0, m)); uint64_t was = m[0]; assert(!CTX(Map, s, 0, 2, 0, m) && m[0] == was);
    clear(b0, 1); CTX(CopyResource, s, b); assert(!CTX(Map, s, 0, 3, 0, m) && *(uint32_t *)m[0] == 0xff0000ff);
    puts("staging ok");

    /* an event with nothing before it since the last commit ends with that work, not with the next frame's; asking again and again rests */
    id<MTLSharedEvent> hold = [g_dev newSharedEvent]; uint32_t qd[2] = {0, 0}, done = 0; obj *q = 0; assert(!w_ID3D11Device_CreateQuery(0, qd, &q) && CTX(GetData, q, &done, 4, 0) == 0x887a0001u);
    flush(1); [cb() encodeWaitForEvent:hold value:1]; flush(0); CTX(End, q); assert(!g_cb);
    double began = CACurrentMediaTime(); for (int i = 0; i < 60; i++) assert(CTX(GetData, q, &done, 4, 0) == 1 && !g_cb); assert(CACurrentMediaTime() - began > .015);
    hold.signaledValue = 1; while (CTX(GetData, q, &done, 4, 0)) assert(CACurrentMediaTime() - began < 20); assert(done == 1);
    /* with work before it, it ends with that work, and a program that says so does not send it */
    clear(b0, 0); CTX(End, q); clear(b0, 1); assert(CTX(GetData, q, &done, 4, 1) == 1 && nclr && CTX(GetData, q, &done, 4, 0) <= 1 && !g_cb && !nclr); while (CTX(GetData, q, &done, 4, 0)) assert(CACurrentMediaTime() - began < 20);
    puts("queries ok");

    /* discarded memory comes back only once the GPU is past the work that could read it */
    uint32_t bd[6] = {1000, 2, 4, 0x10000}; obj *k = 0, *out = 0; assert(!mkbuffer(bd, 0, &k)); void *first = k->buf.contents; uint32_t od[6] = {1000, 3, 0, 0x30000}; void *seen[8];
    [cb() encodeWaitForEvent:hold value:2]; obj *copies[8];
    for (uint32_t i = 0; i < 8; i++) { assert(!CTX(Map, k, 0, 4, 0, m)); seen[i] = (void *)m[0]; assert(seen[i] != first); for (uint32_t j = 0; j < i; j++) assert(seen[j] != seen[i]); *(uint32_t *)m[0] = 100 + i; assert(!mkbuffer(od, 0, &copies[i])); CTX(CopyResource, copies[i], k); if (i == 3) flush(0); }
    flush(0); hold.signaledValue = 2; flush(1); while (g_done < g_ser - 1) usleep(100);
    for (uint32_t i = 0; i < 8; i++) { assert(!CTX(Map, copies[i], 0, 1, 0, m) && *(uint32_t *)m[0] == 100 + i); }
    assert(!CTX(Map, k, 0, 4, 0, m)); assert((void *)m[0] == first);
    uint32_t v[250]; for (int i = 0; i < 250; i++) v[i] = i; CTX(UpdateSubresource, k, 0, 0, v, 0, 0); assert(!mkbuffer(od, 0, &out)); CTX(CopyResource, out, k); assert(!CTX(Map, out, 0, 1, 0, m) && !memcmp((void *)m[0], v, 1000));
    bd[0] = 8 << 20; assert(!mkbuffer(bd, 0, &k)); for (int i = 0; i < 30; i++) CTX(Map, k, 0, 4, 0, m); assert(g_pooled <= 64u << 20);
    puts("discards ok"); return 0; } }
