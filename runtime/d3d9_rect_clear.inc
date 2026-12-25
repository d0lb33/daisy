/* D3D9 screen coordinates, with exclusive right/bottom. A Metal load
   action covers the entire attachment, including pixels outside the viewport.
   For a partial colour clear, clear a small same-format tile and copy only
   the clipped region. The tile is private to the device command queue. */
typedef struct { int32_t l,t,r,b; } d9_box;
static d9_box d9_intersect(d9_box a,d9_box b) {
    return (d9_box){MAX(a.l,b.l),MAX(a.t,b.t),MIN(a.r,b.r),MIN(a.b,b.b)};
}
static int d9_empty(d9_box q) {return q.l>=q.r || q.t>=q.b;}
static d9_box d9_clip_clear(uint32_t w,uint32_t h,const uint32_t *vp,const int32_t *sc) {
    d9_box q={0,0,(int32_t)w,(int32_t)h};
    if (vp) q=d9_intersect(q,(d9_box){MIN(w,vp[0]),MIN(h,vp[1]),
        MIN(w,(uint64_t)vp[0]+vp[2]),MIN(h,(uint64_t)vp[1]+vp[3])});
    if (sc) q=d9_intersect(q,(d9_box){sc[0],sc[1],sc[2],sc[3]});
    return q;
}
static BOOL d9_fill_box(id<MTLCommandBuffer> cmd,id<MTLTexture> dest,
                        NSUInteger slice,NSUInteger level,id<MTLTexture> *cache,
                        d9_box box,uint32_t c) {
    if (d9_empty(box)) return YES;
    NSUInteger w=box.r-box.l,h=box.b-box.t;
    if (!*cache || (*cache).pixelFormat!=dest.pixelFormat || (*cache).width!=w || (*cache).height!=h) {
        MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:dest.pixelFormat width:w height:h mipmapped:NO];
        td.usage=MTLTextureUsageRenderTarget;
        td.storageMode=MTLStorageModePrivate;
        id<MTLTexture> next=[dest.device newTextureWithDescriptor:td];
        if (!next) return NO;
        [*cache release]; *cache=next;
    }
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture=*cache;
    rp.colorAttachments[0].loadAction=MTLLoadActionClear;
    rp.colorAttachments[0].storeAction=MTLStoreActionStore;
    rp.colorAttachments[0].clearColor=MTLClearColorMake(((c>>16)&255)/255.,((c>>8)&255)/255.,(c&255)/255.,(c>>24)/255.);
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:rp];
    if (!e) return NO;
    [e endEncoding];
    id<MTLBlitCommandEncoder> b=[cmd blitCommandEncoder];
    if (!b) return NO;
    [b copyFromTexture:*cache sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
        sourceSize:MTLSizeMake(w,h,1) toTexture:dest destinationSlice:slice destinationLevel:level
        destinationOrigin:MTLOriginMake(box.l,box.t,0)];
    [b endEncoding];
    return YES;
}

/* What neither a load action nor a copy can do needs a draw: one triangle over the whole target, cut to a box. */
static id<MTLRenderPipelineState> d9_own_pipeline(id<MTLDevice> dev,MTLPixelFormat f,int show) {
    static struct {MTLPixelFormat f; int show; id<MTLRenderPipelineState> p;} made[8]; static int n;
    for (int i=0;i<n;++i) if (made[i].f==f && made[i].show==show) return made[i].p;
    if (n==8) return nil;
    static id<MTLLibrary> lib;
    NSError *err=nil;
    if (!lib) lib=[dev newLibraryWithSource:
        @"#include <metal_stdlib>\nusing namespace metal;\n"
         "vertex float4 d9_corner(uint i [[vertex_id]],constant float &z [[buffer(0)]]) {return float4(i==1?3:-1,i==2?3:-1,z,1);}\n"
         "fragment half4 d9_opaque(float4 p [[position]],texture2d<half> t [[texture(0)]]) {return half4(t.read(uint2(p.xy)).rgb,1);}\n"
        options:nil error:&err];
    MTLRenderPipelineDescriptor *pd=[MTLRenderPipelineDescriptor new];
    id<MTLFunction> v=[lib newFunctionWithName:@"d9_corner"],s=show?[lib newFunctionWithName:@"d9_opaque"]:nil;
    pd.vertexFunction=v; pd.fragmentFunction=s;
    if (show) pd.colorAttachments[0].pixelFormat=f;
    else { pd.depthAttachmentPixelFormat=f; if (f==MTLPixelFormatDepth32Float_Stencil8) pd.stencilAttachmentPixelFormat=f; }
    id<MTLRenderPipelineState> p=v?[dev newRenderPipelineStateWithDescriptor:pd error:&err]:nil;
    [v release]; [s release]; [pd release];
    if (!p) fprintf(stderr,"d3d: no pipeline of its own for format %lu: %s\n",(unsigned long)f,err.localizedDescription.UTF8String?:"");
    made[n].f=f; made[n].show=show; made[n++].p=p;     /* a failure is kept too: it would only fail again */
    return p;
}
static BOOL d9_fill_depth(id<MTLCommandBuffer> cmd,id<MTLTexture> dest,NSUInteger slice,NSUInteger level,
                          d9_box box,int depth,float z,int stencil,uint32_t value) {
    if (d9_empty(box)) return YES;
    int has=dest.pixelFormat==MTLPixelFormatDepth32Float_Stencil8;
    stencil=stencil && has; depth=depth!=0;
    id<MTLRenderPipelineState> p=d9_own_pipeline(dest.device,dest.pixelFormat,0);
    if (!p) return NO;
    static id<MTLDepthStencilState> states[4];
    id<MTLDepthStencilState> *st=&states[depth|stencil<<1];
    if (!*st) {
        MTLDepthStencilDescriptor *dd=[MTLDepthStencilDescriptor new];
        dd.depthCompareFunction=MTLCompareFunctionAlways; dd.depthWriteEnabled=depth;
        if (stencil) {
            MTLStencilDescriptor *sd=[MTLStencilDescriptor new];
            sd.depthStencilPassOperation=MTLStencilOperationReplace;
            dd.frontFaceStencil=sd; dd.backFaceStencil=sd; [sd release];
        }
        *st=[dest.device newDepthStencilStateWithDescriptor:dd]; [dd release];
    }
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.depthAttachment.texture=dest; rp.depthAttachment.slice=slice; rp.depthAttachment.level=level;
    rp.depthAttachment.loadAction=MTLLoadActionLoad; rp.depthAttachment.storeAction=MTLStoreActionStore;
    if (has) {
        rp.stencilAttachment.texture=dest; rp.stencilAttachment.slice=slice; rp.stencilAttachment.level=level;
        rp.stencilAttachment.loadAction=MTLLoadActionLoad; rp.stencilAttachment.storeAction=MTLStoreActionStore;
    }
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:rp];
    if (!e) return NO;
    z=z>0?MIN(z,1.f):0;
    [e setRenderPipelineState:p]; [e setDepthStencilState:*st]; [e setStencilReferenceValue:value&0xff];
    [e setScissorRect:(MTLScissorRect){box.l,box.t,box.r-box.l,box.b-box.t}];
    [e setVertexBytes:&z length:4 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return YES;
}
/* A frame has no alpha on Windows, whatever the program left in it. In a window here it would show through as black. */
static BOOL d9_show(id<MTLCommandBuffer> cmd,id<MTLTexture> src,id<MTLTexture> dest,NSUInteger w,NSUInteger h) {
    id<MTLRenderPipelineState> p=d9_own_pipeline(dest.device,dest.pixelFormat,1);
    if (!p || !w || !h) return NO;
    MTLRenderPassDescriptor *rp=[MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture=dest; rp.colorAttachments[0].storeAction=MTLStoreActionStore;
    rp.colorAttachments[0].loadAction=MTLLoadActionClear; rp.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
    id<MTLRenderCommandEncoder> e=[cmd renderCommandEncoderWithDescriptor:rp];
    if (!e) return NO;
    float z=0;
    [e setRenderPipelineState:p]; [e setScissorRect:(MTLScissorRect){0,0,w,h}];
    [e setVertexBytes:&z length:4 atIndex:0]; [e setFragmentTexture:src atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return YES;
}
