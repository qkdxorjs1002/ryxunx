// SPDX-License-Identifier: GPL-2.0-or-later
// Intel Tahoe test of system or app-local Metal. All shader inputs and
// verifier code are ours. The VM contains neither the SDK nor a compiler.
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <atomic>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "target.h"

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr,"RX FAIL Metal line=%d stage=%s\n",__LINE__,#test); return false; \
} } while (0)

static bool complete(id<MTLCommandBuffer> cb)
{
    CHECK(cb);
    // Require exactly one scheduled callback followed by one completion.
    // Own the counter independently of this stack, even on a broken driver.
    auto phase=std::make_shared<std::atomic<unsigned>>(0);
    [cb addScheduledHandler:^(id<MTLCommandBuffer>) {
        unsigned expected=0;
        if (!phase->compare_exchange_strong(expected,1)) phase->store(3);
    }];
    [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
        unsigned expected=1;
        if (!phase->compare_exchange_strong(expected,2)) phase->store(3);
    }];
    [cb commit];
    [cb waitUntilCompleted];
    CHECK(cb.status == MTLCommandBufferStatusCompleted);
    CHECK(phase->load()==2);
    return true;
}

static bool compute(id<MTLDevice> device, id<MTLCommandQueue> queue,
                    id<MTLLibrary> library)
{
    constexpr unsigned n=1u<<18;
    constexpr unsigned bytes=n*sizeof(uint32_t);
    id<MTLFunction> kernel=[library newFunctionWithName:@"ryx_words"];
    CHECK(kernel);
    NSError *err=nil;
    id<MTLComputePipelineState> pipeline=[device newComputePipelineStateWithFunction:kernel error:&err];
    CHECK(pipeline);
    id<MTLBuffer> input[3];
    for (unsigned j=0;j<3;++j) {
        input[j]=[device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        CHECK(input[j] && input[j].contents);
    }
    uint32_t *a=(uint32_t*)input[0].contents, *b=(uint32_t*)input[1].contents;
    uint32_t *out=(uint32_t*)input[2].contents;
    for (unsigned pass=0;pass<3;pass++) {
        uint32_t salt=arc4random();
        for (unsigned i=0;i<n;i++) {
            a[i]=(i*0x9e3779b9u)^salt;
            b[i]=0xaadc0001u-i+pass;
            out[i]=0xdeadbeef;
        }
        id<MTLCommandBuffer> cb=[queue commandBuffer];
        id<MTLComputeCommandEncoder> e=[cb computeCommandEncoder];
        CHECK(e);
        [e setComputePipelineState:pipeline];
        for (unsigned j=0;j<3;j++) [e setBuffer:input[j] offset:0 atIndex:j];
        [e dispatchThreadgroups:MTLSizeMake(n/64,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
        [e endEncoding];
        CHECK(complete(cb));
        unsigned bad=0;
        for (unsigned i=0;i<n;i++) {
            uint32_t expected=(((i*0x9e3779b9u)^salt)^(i*37u))+(0xaadc0001u-i+pass);
            bad+=out[i]!=expected;
        }
        printf("RX Metal compute pass=%u lanes=%u wrong=%u\n",pass+1,n,bad);
        CHECK(!bad);
    }
    return true;
}

static bool show(NSData *bytes, bool pci)
{
    CHECK(bytes.length==RX_STRIDE*RX_HEIGHT);
    CGColorSpaceRef color=CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef provider=CGDataProviderCreateWithCFData((__bridge CFDataRef)bytes);
    CHECK(color && provider);
    CGImageRef frame=CGImageCreate(RX_WIDTH,RX_HEIGHT,8,32,RX_STRIDE,color,
        (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | (CGBitmapInfo)kCGBitmapByteOrder32Little,
        provider,nullptr,false,kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(color);
    CHECK(frame);
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp finishLaunching];
    NSRect area=NSMakeRect(0,0,768,480);
    NSWindow *window=[[NSWindow alloc] initWithContentRect:area
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
        backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed=NO;
    window.title=pci ? @"ryxunx · Apple virtual GPU · Metal · 2560 × 1600" :
                       @"ryxunx · Radeon 890M · Metal · 2560 × 1600";
    NSImageView *view=[[NSImageView alloc] initWithFrame:area];
    view.image=[[NSImage alloc] initWithCGImage:frame size:area.size];
    CGImageRelease(frame);
    view.imageScaling=NSImageScaleProportionallyUpOrDown;
    window.contentView=view;
    [window center];
    [window makeKeyAndOrderFront:nil];
    [NSApp activate];
    [window display];
    // Leave time for a delayed first AppKit frame without lifting this window
    // over Setup Assistant or a locked session. Check visibility externally.
    NSDate *end=[NSDate dateWithTimeIntervalSinceNow:90];
    NSDate *shown=nil;
    while (window.isVisible && end.timeIntervalSinceNow>0 &&
           (!shown || shown.timeIntervalSinceNow>0)) {
        @autoreleasepool {
            if (!shown && (window.occlusionState & NSWindowOcclusionStateVisible))
                shown=[NSDate dateWithTimeIntervalSinceNow:30];
            NSEvent *event=[NSApp nextEventMatchingMask:NSEventMaskAny
                untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05] inMode:NSDefaultRunLoopMode dequeue:YES];
            if (event) [NSApp sendEvent:event];
            [NSApp updateWindows];
        }
    }
    [window orderOut:nil];
    return true;
}

static bool raster(id<MTLDevice> device, id<MTLCommandQueue> queue, id<MTLLibrary> lib, bool pci)
{
    MTLRenderPipelineDescriptor *desc=[MTLRenderPipelineDescriptor new];
    desc.vertexFunction=[lib newFunctionWithName:@"ryx_vertex"];
    desc.fragmentFunction=[lib newFunctionWithName:@"ryx_fragment"];
    desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
    CHECK(desc.vertexFunction && desc.fragmentFunction);
    NSError *err=nil;
    id<MTLRenderPipelineState> pipe=[device newRenderPipelineStateWithDescriptor:desc error:&err];
    CHECK(pipe);
    MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:RX_WIDTH height:RX_HEIGHT mipmapped:NO];
    td.storageMode=MTLStorageModePrivate;
    td.usage=MTLTextureUsageRenderTarget;
    id<MTLTexture> surface=[device newTextureWithDescriptor:td];
    id<MTLBuffer> dst=[device newBufferWithLength:RX_STRIDE*RX_HEIGHT options:MTLResourceStorageModeShared];
    CHECK(surface && dst && dst.contents);
    auto pixels=static_cast<uint32_t *>(dst.contents);
    NSData *preview=nil;
    for (unsigned pass=0;pass<RX_PASSES;pass++) {
        rx_clip clip=rx_clips[pass];
        memset(pixels,0xa5,RX_STRIDE*RX_HEIGHT);
        MTLRenderPassDescriptor *render=[MTLRenderPassDescriptor renderPassDescriptor];
        render.colorAttachments[0].texture=surface;
        render.colorAttachments[0].loadAction=MTLLoadActionClear;
        render.colorAttachments[0].storeAction=MTLStoreActionStore;
        render.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
        id<MTLCommandBuffer> cb=[queue commandBuffer];
        id<MTLRenderCommandEncoder> e=[cb renderCommandEncoderWithDescriptor:render];
        CHECK(e);
        [e setRenderPipelineState:pipe];
        [e setScissorRect:MTLScissorRect{clip.x,clip.y,clip.w,clip.h}];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [e endEncoding];
        id<MTLBlitCommandEncoder> blit=[cb blitCommandEncoder];
        CHECK(blit);
        [blit copyFromTexture:surface sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
              sourceSize:MTLSizeMake(RX_WIDTH,RX_HEIGHT,1) toBuffer:dst destinationOffset:0
              destinationBytesPerRow:RX_STRIDE destinationBytesPerImage:RX_STRIDE*RX_HEIGHT];
        [blit endEncoding];
        CHECK(complete(cb));
        size_t bad=rx_mismatches(pixels,clip);
        printf("RX Metal raster pass=%u pixels=%d wrong=%zu\n",pass+1,RX_PIXELS,bad);
        CHECK(!bad);
        if (pass==0) preview=[NSData dataWithBytes:pixels length:RX_STRIDE*RX_HEIGHT];
        pixels[RX_PIXELS/2+pass]^=1;
        CHECK(rx_mismatches(pixels,clip)==1);
    }
    return show(preview,pci);
}

static bool run(bool loadOnly,bool systemDevice,bool pci)
{
    NSString *exe=NSBundle.mainBundle.executablePath;
    CHECK(exe.length);
    NSString *folder=exe.stringByDeletingLastPathComponent;
    using Open=id<MTLDevice> (*)(io_service_t);
    Open openDevice=nullptr;
    if (!systemDevice) {
        NSString *plugin=[folder stringByAppendingPathComponent:@"XnuCpuMetal.bundle/Contents/MacOS/XnuCpuMetal"];
        void *image=dlopen(plugin.fileSystemRepresentation,RTLD_NOW|RTLD_LOCAL);
        if (!image) fprintf(stderr,"RX Metal plugin error %s\n",dlerror());
        CHECK(image);
        openDevice=reinterpret_cast<Open>(dlsym(image,"rx_open_renderer"));
        CHECK(openDevice);
        if (loadOnly) return true;
    }
    // The guest enumerates the Apple PCI device. Only the host can certify
    // the physical adapter, independently of the guest registry comparison.
    const char *service=pci ? "AppleParavirtAccelerator" : "XnuCpuMetalAccelerator";
    io_service_t port=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching(service));
    CHECK(port);
    uint64_t rid=0;
    bool known=IORegistryEntryGetRegistryEntryID(port,&rid)==KERN_SUCCESS && rid!=0;
    id<MTLDevice> gpu=systemDevice ? MTLCreateSystemDefaultDevice() : openDevice(port);
    IOObjectRelease(port);
    CHECK(gpu);
    CHECK(known && gpu.registryID==rid);
    if (pci) {
        printf("RX Metal PCI default device matches AppleParavirtAccelerator\n");
    } else {
        if (systemDevice) {
            CHECK([gpu.name containsString:@"Radeon"] && [gpu.name containsString:@"890M"]);
        }
        printf("RX Metal %s device opened on Radeon 890M\n",systemDevice?"system":"app");
    }
    id<MTLCommandQueue> queue=[gpu newCommandQueueWithMaxCommandBufferCount:2];
    CHECK(queue);
    NSData *input=[NSData dataWithContentsOfFile:[folder stringByAppendingPathComponent:@"panel.metallib"]];
    CHECK(input.length>0 && input.length<(1u<<20));
    dispatch_data_t code=dispatch_data_create(input.bytes,input.length,
        dispatch_get_global_queue(QOS_CLASS_DEFAULT,0),DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NSError *err=nil;
    id<MTLLibrary> library=[gpu newLibraryWithData:code error:&err];
    if (!library && err) fprintf(stderr,"RX shader library failure %ld\n",(long)err.code);
    CHECK(library);
    CHECK(compute(gpu,queue,library));
    CHECK(raster(gpu,queue,library,pci));
    if (pci) printf("RX PASS Apple PCI Metal compute and render\n");
    else printf("RX PASS %s Metal compute and render on Radeon\n",systemDevice?"system":"app-local");
    return true;
}

int main(int argc,const char **argv)
{
    setvbuf(stdout,nullptr,_IOLBF,0);
    bool loadOnly=argc==2 && !strcmp(argv[1],"--load-only");
    bool pci=argc==2 && !strcmp(argv[1],"--pci");
    bool systemDevice=pci || (argc==2 && !strcmp(argv[1],"--system"));
    if (argc!=1 && !loadOnly && !systemDevice) return 64;
    @autoreleasepool {
        @try {
            return run(loadOnly,systemDevice,pci)?0:1;
        } @catch (NSException *exc) {
            fprintf(stderr,"RX Metal exception %s\n",exc.name.UTF8String);
            return 2;
        }
    }
}
