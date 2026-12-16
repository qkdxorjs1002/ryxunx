// SPDX-License-Identifier: GPL-2.0-only
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <sys/utsname.h>

static int desktop(void)
{
    [NSApplication sharedApplication];
    BOOL finder = [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.finder"].count > 0;
    BOOL dock = [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.dock"].count > 0;
    BOOL windowServer = NSScreen.screens.count > 0;
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(CGMainDisplayID());
    if (mode) {
        printf("RX_MAC panel width=%zu height=%zu hz=%.3f\n",
               CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode),
               CGDisplayModeGetRefreshRate(mode));
        CGDisplayModeRelease(mode);
    }
    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(32, 64, 480, 140)
                       styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    w.title = @"ryxunx  ·  Tahoe UI test";
    NSTextField *label = [NSTextField labelWithString:@"AppKit  /  x86_64"];
    label.font = [NSFont systemFontOfSize:24 weight:NSFontWeightMedium];
    label.frame = NSMakeRect(30, 50, 410, 40);
    [w.contentView addSubview:label];
    [w orderFrontRegardless];
    [w display];
    BOOL shown = NO;
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:3];
    while (!shown && [deadline timeIntervalSinceNow] > 0) {
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        NSArray *info = CFBridgingRelease(CGWindowListCopyWindowInfo(
            kCGWindowListOptionIncludingWindow, (CGWindowID)w.windowNumber));
        for (NSDictionary *row in info)
            if ([row[(__bridge NSString *)kCGWindowIsOnscreen] boolValue]) shown = YES;
    }
    [w orderOut:nil];
    printf("RX_MAC desktop display=%d appkit_window=%d finder=%d dock=%d\n",
           (int)windowServer, (int)shown, (int)finder, (int)dock);
    return !(windowServer && shown && finder && dock);
}

static int metal(void)
{
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    if (!d) {
        puts("RX_MAC metal unavailable (no Metal device)");
        return 77;
    }
    NSError *error = nil;
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
                     "kernel void twice(device uint *a [[buffer(0)]], "
                     "uint i [[thread_position_in_grid]]) {a[i]=2*a[i]+1;}";
    id<MTLLibrary> lib = [d newLibraryWithSource:src options:nil error:&error];
    if (!lib) { NSLog(@"%@", error); return 1; }
    id<MTLComputePipelineState> ps = [d newComputePipelineStateWithFunction:
        [lib newFunctionWithName:@"twice"] error:&error];
    if (!ps) { NSLog(@"%@", error); return 1; }
    const NSUInteger n = 1u << 22;
    id<MTLBuffer> b = [d newBufferWithLength:n*sizeof(uint32_t) options:MTLResourceStorageModeShared];
    if (!b) return 1;
    uint32_t *words = b.contents;
    for (NSUInteger i=0; i<n; i++) words[i]=(uint32_t)i;
    id<MTLCommandQueue> queue = [d newCommandQueue];
    id<MTLCommandBuffer> cb = [queue commandBuffer];
    id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
    if (!enc) return 1;
    [enc setComputePipelineState:ps];
    [enc setBuffer:b offset:0 atIndex:0];
    [enc dispatchThreadgroups:MTLSizeMake(n/64,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
    [enc endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.status != MTLCommandBufferStatusCompleted) { NSLog(@"%@", cb.error); return 1; }
    NSUInteger bad = 0;
    for (NSUInteger i=0; i<n; i++) bad += words[i] != 2*i+1;
    printf("RX_MAC metal device=%s elements=%lu wrong=%lu\n",
           d.name.UTF8String, (unsigned long)n, (unsigned long)bad);
    return bad != 0;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc != 2) return 2;
        struct utsname info;
        if (uname(&info)) return 1;
        NSOperatingSystemVersion version = NSProcessInfo.processInfo.operatingSystemVersion;
        printf("RX_MAC macOS=%ld.%ld.%ld Darwin=%s arch=%s\n",
               (long)version.majorVersion, (long)version.minorVersion,
               (long)version.patchVersion, info.release, info.machine);
        if (!strcmp(argv[1], "desktop")) return desktop();
        if (!strcmp(argv[1], "metal")) return metal();
        return 2;
    }
}
