#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <assert.h>
#include "d3d9_rect_clear.inc"
int main(void) { @autoreleasepool {
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue=[device newCommandQueue];
    assert(queue);
    id<MTLTexture> tile=nil;
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1024 height:1024 mipmapped:NO];
    td.storageMode=MTLStorageModeShared;
    id<MTLTexture> t=[device newTextureWithDescriptor:td];
    assert(t);
    uint32_t *data=calloc(1024*1024,4);
    for(int i=0;i<1024*1024;i++) data[i]=0xff334455;
    MTLRegion extent=MTLRegionMake2D(0,0,1024,1024);
    [t replaceRegion:extent mipmapLevel:0 withBytes:data bytesPerRow:4096];
    id<MTLCommandBuffer> cmd=[queue commandBuffer];
    d9_box clip=d9_clip_clear(1024,1024,(uint32_t[]){0,0,16,16},NULL);
    assert(d9_fill_box(cmd,t,0,0,&tile,clip,0xff00cc33));
    d9_box q=d9_clip_clear(1024,1024,(uint32_t[]){48,68,80,60},(int32_t[]){10,72,100,512});
    q=d9_intersect(q,(d9_box){-99,64,92,999});
    assert(d9_fill_box(cmd,t,0,0,&tile,q,0xff996677));
    [cmd commit];[cmd waitUntilCompleted];
    assert(cmd.status==MTLCommandBufferStatusCompleted);
    [t getBytes:data bytesPerRow:4096 fromRegion:extent mipmapLevel:0];
    for(int y=0;y<1024;y++) for(int x=0;x<1024;x++){
        uint32_t want=x<16&&y<16 ? 0xff00cc33 : x>=48&&x<92&&y>=72&&y<128 ? 0xff996677 : 0xff334455;
        assert(data[y*1024+x]==want);
    }
    puts("PASS: Metal readback matched 1,048,576 pixels, including the 16x16 clear and overlapping viewport/scissor bounds.");
    free(data); [t release]; [tile release]; [queue release]; [device release];
    return 0;
}}
