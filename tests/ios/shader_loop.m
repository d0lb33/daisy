// Shaders that count through their inputs and outputs in a loop: v[aL + n], v[a0.x + n] and o[aL + n].
#import <Metal/Metal.h>
#include "../../runtime/d3d9_shader.h"
#include <assert.h>
#include <math.h>
#include <string.h>

enum { Temp, Input, Const, Addr, Output = 6, Int, Color, Loop = 15 };
#define REG(type, n) (1u << 31 | ((type) & 7u) << 28 | ((type) >> 3) << 11 | (n))
#define DST(type, n) (REG(type, n) | 0xfu << 16)
#define SRC(type, n) (REG(type, n) | 0xe4u << 16)
#define REL (1u << 13)
#define OP(op, words) ((uint32_t)(op) | (uint32_t)(words) << 24)
#define DCL(usage, index, reg) OP(31, 2), 1u << 31 | (usage) | (index) << 16, reg
#define F(x) ((union { float f; uint32_t u; }){x}).u

static NSString *msl(const uint32_t *code, size_t n, const char *name) {
    shader_key key; memset(&key, 0, sizeof key); memset(key.attr_slot, -1, sizeof key.attr_slot);
    for (int i = 0; i < 16; i++) key.samp_kind[i] = 2;
    snprintf(key.fname, sizeof key.fname, "%s", name);
    char err[256] = "";
    char *s = shader_to_msl(code, n, &key, 0, err, sizeof err);
    if (!s || err[0]) { fprintf(stderr, "%s: %s\n", name, err); exit(1); }
    return @(s);
}
int main(void) { @autoreleasepool {
    // The vertex shader sends 1, 2 and 4 through o[aL + 1]; v[a0.x] is the corner's place, so nothing is drawn without it.
    const uint32_t vs[] = {0xfffe0300,
        DCL(0, 0, DST(Input, 0)), DCL(0, 0, DST(Output, 0)),
        DCL(5, 0, DST(Output, 1)), DCL(5, 1, DST(Output, 2)), DCL(5, 2, DST(Output, 3)),
        OP(81, 5), DST(Const, 0), F(0), F(0), F(0), F(1), OP(81, 5), DST(Const, 1), F(1), F(1), F(1), F(1),
        OP(48, 5), DST(Int, 0), 3, 0, 1, 0,
        OP(46, 2), DST(Addr, 0), SRC(Const, 0),
        OP(1, 3), DST(Output, 0), SRC(Input, 0) | REL, REG(Addr, 0),
        OP(1, 2), DST(Temp, 0), SRC(Const, 1),
        OP(27, 2), SRC(Loop, 0), SRC(Int, 0),
        OP(1, 3), DST(Output, 1) | REL, REG(Loop, 0), SRC(Temp, 0),
        OP(2, 3), DST(Temp, 0), SRC(Temp, 0), SRC(Temp, 0),
        OP(29, 0), 0xffff};
    // The pixel shader adds v[aL + 1] up for aL = 0 and 1: 2 + 4, and not the 1.
    const uint32_t ps[] = {0xffff0300,
        DCL(5, 0, DST(Input, 0)), DCL(5, 1, DST(Input, 1)), DCL(5, 2, DST(Input, 2)),
        OP(81, 5), DST(Const, 0), F(0), F(0), F(0), F(0),
        OP(48, 5), DST(Int, 0), 2, 0, 1, 0,
        OP(1, 2), DST(Temp, 0), SRC(Const, 0),
        OP(27, 2), SRC(Loop, 0), SRC(Int, 0),
        OP(2, 4), DST(Temp, 0), SRC(Temp, 0), SRC(Input, 1) | REL, REG(Loop, 0),
        OP(29, 0), OP(1, 2), DST(Color, 0), SRC(Temp, 0), 0xffff};
    NSString *vsrc = msl(vs, sizeof vs / 4, "loop_vs"), *psrc = msl(ps, sizeof ps / 4, "loop_ps");
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice(); assert(dev);
    NSError *e = nil;
    id<MTLLibrary> pl = [dev newLibraryWithSource:psrc options:nil error:&e];
    if (!pl) { fprintf(stderr, "%s\n%s\n", psrc.UTF8String, e.description.UTF8String); return 1; }
    id<MTLLibrary> vl = [dev newLibraryWithSource:vsrc options:nil error:&e];
    if (!vl) { fprintf(stderr, "%s\n%s\n", vsrc.UTF8String, e.description.UTF8String); return 1; }
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [vl newFunctionWithName:@"loop_vs"]; d.fragmentFunction = [pl newFunctionWithName:@"loop_ps"];
    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
    int slot = attr_slot_for(0, 0);
    vd.attributes[slot].format = MTLVertexFormatFloat4; vd.attributes[slot].bufferIndex = ATTR_DEFAULT_BUFFER;
    vd.layouts[ATTR_DEFAULT_BUFFER].stride = 16;
    d.vertexDescriptor = vd;
    d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
    id<MTLRenderPipelineState> pso = [dev newRenderPipelineStateWithDescriptor:d error:&e];
    if (!pso) { fprintf(stderr, "%s\n", e.description.UTF8String); return 1; }
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:4 height:4 mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModeShared;
    id<MTLTexture> t = [dev newTextureWithDescriptor:td];
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new];
    rp.colorAttachments[0].texture = t; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLBuffer> zero = [dev newBufferWithLength:8192 options:0];
    id<MTLCommandBuffer> cb = [[dev newCommandQueue] commandBuffer];
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
    [enc setRenderPipelineState:pso];
    for (int i = 0; i < 8; i++) { [enc setVertexBuffer:zero offset:0 atIndex:i]; [enc setFragmentBuffer:zero offset:0 atIndex:i]; }
    const float corners[3][4] = {{-1, -1, .5f, 1}, {3, -1, .5f, 1}, {-1, 3, .5f, 1}};
    [enc setVertexBytes:corners length:sizeof corners atIndex:ATTR_DEFAULT_BUFFER];
    [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [enc endEncoding]; [cb commit]; [cb waitUntilCompleted];
    float px[4]; [t getBytes:px bytesPerRow:64 fromRegion:MTLRegionMake2D(1, 1, 1, 1) mipmapLevel:0];
    printf("the loop adds up to %g %g %g %g\n", px[0], px[1], px[2], px[3]);
    for (int i = 0; i < 4; i++) if (fabsf(px[i] - 6) > 1e-4) return 1;
    puts("passed"); return 0;
} }
