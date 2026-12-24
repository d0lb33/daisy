// Exercise the PE32+ resource methods on real Metal textures without a game or shaders.
#include "../../w64/d3d11.m"
#undef NDEBUG
#include <assert.h>
#include <sys/mman.h>

id<MTLFence> pe2_present_fence;
uint64_t w64_memory_limit(void) { return 0; }
static void unused(void) {}
void *w64_native_fn(const char *dll, const char *name) { return unused; }
void *w64_trace_method(const char *i, const char *m, void *f) { return f; }

#define WRITE w_ID3D12Resource_WriteToSubresource
#define READ w_ID3D12Resource_ReadFromSubresource

static void check_texture(uint32_t depth) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                               width:8 height:8 mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;
    if (depth > 1) { d.textureType = MTLTextureType3D; d.depth = depth; }
    t12 r = {0};
    r.tex = [g_dev newTextureWithDescriptor:d];
    assert(r.tex);
    uint32_t rgba = 28;
    memcpy(r.desc + 32, &rgba, sizeof rgba);

    // A 3x2 box inside an 8x8 texture. Both the row and slice strides change on readback.
    uint32_t box[] = {2, 3, 0, 5, 5, depth};
    uint8_t src[2*80], dst[2*96], expected[sizeof dst];
    memset(src, 0xcc, sizeof src);
    memset(dst, 0xa5, sizeof dst);
    memset(expected, 0xa5, sizeof expected);
    for (unsigned z = 0; z < depth; z++)
        for (unsigned y = 0; y < 2; y++)
            for (unsigned x = 0; x < 12; x++)
                expected[z*96 + y*40 + x] = src[z*80 + y*32 + x] = 24*z + 12*y + x;
    assert(!WRITE(&r, 0, box, src, 32, 80));
    assert(!READ(&r, dst, 40, 96, 0, box));
    assert(!memcmp(expected, dst, sizeof dst));

    // The final row may end at the last byte of an allocation, with no trailing padding.
    size_t page = getpagesize();
    uint8_t *mem = mmap(NULL, 2*page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(mem != MAP_FAILED && !mprotect(mem + page, page, PROT_NONE));
    size_t len = 80*(depth-1) + 32 + 12;
    uint8_t *end = mem + page - len;
    memcpy(end, src, len);
    assert(!WRITE(&r, 0, box, end, 32, 80));
    memset(end, 0xcc, len);
    assert(!READ(&r, end, 32, 80, 0, box));
    assert(!memcmp(src, end, len));
    munmap(mem, 2*page);

    assert(WRITE(&r, 0, box, src, 11, 80) == E_INVALIDARG);
    if (depth > 1) {
        assert(READ(&r, dst, 40, 51, 0, box) == E_INVALIDARG);
        assert(WRITE(&r, 1, box, src, 32, 80) == E_INVALIDARG);
    }
    box[3] = box[0];
    assert(!WRITE(&r, 0, box, src, 0, 0));
    assert(!READ(&r, dst, 0, 0, 0, box));
    assert(!memcmp(expected, dst, sizeof dst));
    [r.tex release];
}
// Both a single-channel row and a row of compression blocks can be smaller than the guest pitch.
static void check_format(MTLPixelFormat metal, uint32_t dxgi, unsigned width, unsigned height, unsigned bytes) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:metal
                                                                               width:width height:height mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;
    t12 r = {0};
    r.tex = [g_dev newTextureWithDescriptor:d];
    assert(r.tex);
    memcpy(r.desc + 32, &dxgi, sizeof dxgi);
    uint8_t pixels[64], out[64] = {0};
    for (unsigned i = 0; i < sizeof pixels; i++) pixels[i] = i + 1;
    assert(!WRITE(&r, 0, NULL, pixels, 32, 0));
    assert(!READ(&r, out, 32, 0, 0, NULL));
    for (unsigned i = 0; i < sizeof out; i++)
        assert(out[i] == (i % 32 < bytes ? pixels[i] : 0));
    [r.tex release];
}

// A caller probing the API at startup may use a different version of a feature struct.
static void check_features(void) {
    uint32_t data[16], before[16];
    memset(before, 0xa5, sizeof before);
    memcpy(data, before, sizeof data);
    #define QUERY(f, p, n) w_ID3D12Device_CheckFeatureSupport(NULL, f, p, n)
    assert(QUERY(8, data, 4) == E_INVALIDARG);  // OPTIONS1 needs 24 bytes
    assert(QUERY(7, data, 8) == E_INVALIDARG);  // SHADER_MODEL needs 4
    assert(QUERY(37, NULL, 24) == E_INVALIDARG);
    assert(QUERY(9, data, 16) == E_INVALIDARG); // unassigned ID
    assert(!memcmp(data, before, sizeof data));
    assert(!QUERY(8, data, 24) && data[0] == 1 && data[6] == before[6]);
    data[0] = 0x67;
    assert(!QUERY(7, data, 4) && data[0] == 0x66);
    struct { uint32_t count; const uint32_t *levels; uint32_t best; } request = {1, NULL, 0};
    assert(QUERY(2, (uint32_t *)&request, sizeof request) == E_INVALIDARG);
    uint32_t levels[] = {0xb000, 0xc200, 0xc100};
    request.levels = levels;
    request.count = 3;
    assert(!QUERY(2, (uint32_t *)&request, sizeof request) && request.best == 0xc100);
    assert(request.levels == levels && request.count == 3);
    memset(data, 0xa5, sizeof data);
    assert(!QUERY(51, data, 32) && !memcmp(data, before, 28) && !data[7] && data[8] == before[8]);
    #undef QUERY
}
int main(void) { @autoreleasepool {
    g_dev = MTLCreateSystemDefaultDevice();
    assert(g_dev);
    g12q[0] = [g_dev newCommandQueue];
    check_features();
    check_texture(1);
    check_texture(2);
    check_format(MTLPixelFormatR8Unorm, 61, 7, 2, 7);
    if (g_dev.supportsBCTextureCompression) check_format(MTLPixelFormatBC1_RGBA, 71, 8, 8, 16);
    puts("device checks ok");
    return 0;
} }
