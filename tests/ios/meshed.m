// A geometry shader's picture, drawn as one vertex shader and as a mesh shader (tools/stagemerge.py). They must match in every pixel.
// meshed <folder of converted shaders> <vx name> <mesh name> <ps name> <points> <instances>
#import <Metal/Metal.h>
static NSDictionary *load(id<MTLDevice> d, NSString *b, id<MTLFunction> __strong *f) {
    id<MTLLibrary> l = [d newLibraryWithURL:[NSURL fileURLWithPath:[b stringByAppendingString:@".metallib"]] error:nil]; *f = [l newFunctionWithName:l.functionNames.firstObject];
    return [NSJSONSerialization JSONObjectWithData:[NSData dataWithContentsOfFile:[b stringByAppendingString:@".json"]] options:0 error:nil];
}
int main(int c, char **v) { @autoreleasepool {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice(); NSString *dir = @(v[1]); id<MTLFunction> f[3]; NSDictionary *r = nil;
    for (int i = 0; i < 3; i++) { NSDictionary *x = load(d, [dir stringByAppendingPathComponent:@(v[2 + i])], &f[i]); if (!i) r = x; if (!f[i]) { printf("no function %s\n", v[2 + i]); return 1; } }
    int off = -1; for (NSDictionary *x in r[@"TopLevelArgumentBuffer"]) if ([x[@"Space"] intValue] == 2000) off = [x[@"EltOffset"] intValue] - 8 * [x[@"Slot"] intValue];
    NSString *pull = [NSString stringWithContentsOfFile:[dir stringByAppendingPathComponent:[@(v[3]) stringByAppendingString:@".pull"]] encoding:4 error:nil]; int np, nv, vpp, out, slot, n, inst; if (sscanf(pull.UTF8String, "%d %d %d %d %d\n%d %d", &np, &nv, &vpp, &out, &slot, &n, &inst) != 7) return 1;
    uint32_t points = atoi(v[5]), ni = atoi(v[6]), W = 512; id<MTLBuffer> vb = [d newBufferWithLength:12 * points options:0], P = [d newBufferWithLength:256 options:0]; float *p = vb.contents; uint32_t *q = P.contents;
    for (uint32_t i = 0; i < points; i++) { p[3 * i] = (i * 7919 % 1009) / 504.5f - 1; p[3 * i + 1] = (i * 104729 % 997) / 498.5f - 1; p[3 * i + 2] = (float)i; }
    q[6] = points / nv; q[8] = 12; uint8_t root[128] = {0}; uint64_t a[3] = {P.gpuAddress, P.gpuAddress, vb.gpuAddress}; memcpy(root + off, a, 24);
    id<MTLCommandQueue> cq = [d newCommandQueue]; id<MTLBuffer> img[2]; double ms[2]; NSError *e = nil;
    for (int k = 0; k < 2; k++) {
        id<MTLRenderPipelineState> s; if (k) { MTLMeshRenderPipelineDescriptor *m = [MTLMeshRenderPipelineDescriptor new]; m.meshFunction = f[1]; m.fragmentFunction = f[2]; m.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; m.colorAttachments[0].blendingEnabled = YES; m.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha; s = [d newRenderPipelineStateWithMeshDescriptor:m options:0 reflection:nil error:&e]; }
        else { MTLRenderPipelineDescriptor *m = [MTLRenderPipelineDescriptor new]; m.vertexFunction = f[0]; m.fragmentFunction = f[2]; m.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; m.colorAttachments[0].blendingEnabled = YES; m.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha; s = [d newRenderPipelineStateWithDescriptor:m error:&e]; }
        if (!s) { printf("pipeline %d: %s\n", k, e.localizedDescription.UTF8String); return 1; }
        MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:W height:W mipmapped:NO]; t.usage = MTLTextureUsageRenderTarget; id<MTLTexture> x = [d newTextureWithDescriptor:t]; img[k] = [d newBufferWithLength:W * W * 4 options:0];
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new]; rp.colorAttachments[0].texture = x; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> b = [cq commandBuffer]; id<MTLRenderCommandEncoder> re = [b renderCommandEncoderWithDescriptor:rp]; [re setRenderPipelineState:s]; [re setFragmentBytes:root length:128 atIndex:2]; uint32_t z[5] = {0};
        for (id<MTLBuffer> u in @[P, vb]) [re useResource:u usage:MTLResourceUsageRead stages:k ? MTLRenderStageMesh : MTLRenderStageVertex];
        if (k) { [re setMeshBytes:root length:128 atIndex:2]; [re drawMeshThreadgroups:MTLSizeMake((q[6] * inst + n - 1) / n, ni, 1) threadsPerObjectThreadgroup:MTLSizeMake(1, 1, 1) threadsPerMeshThreadgroup:MTLSizeMake(n, 1, 1)]; }
        else { [re setVertexBytes:root length:128 atIndex:2]; [re setVertexBytes:z length:20 atIndex:4]; [re setVertexBytes:z length:2 atIndex:5]; [re drawPrimitives:out == 2 ? MTLPrimitiveTypeLine : MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:q[6] * vpp instanceCount:ni]; }
        [re endEncoding]; id<MTLBlitCommandEncoder> be = [b blitCommandEncoder]; [be copyFromTexture:x sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W, W, 1) toBuffer:img[k] destinationOffset:0 destinationBytesPerRow:W * 4 destinationBytesPerImage:W * W * 4]; [be endEncoding]; [b commit]; [b waitUntilCompleted];
        if (b.status != MTLCommandBufferStatusCompleted) { printf("GPU: %s\n", b.error.localizedDescription.UTF8String); return 1; } ms[k] = 1e3 * (b.GPUEndTime - b.GPUStartTime);
    }
    uint32_t *A = img[0].contents, *B = img[1].contents, lit = 0, bad = 0; for (uint32_t i = 0; i < W * W; i++) { lit += (A[i] & 0xffffff) != 0; bad += A[i] != B[i]; }
    printf("%u lit, %u different, %d inputs a group, %.2f ms and %.2f ms\n", lit, bad, n * inst, ms[0], ms[1]); return !lit || bad != 0;
} }
