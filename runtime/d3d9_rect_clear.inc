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
