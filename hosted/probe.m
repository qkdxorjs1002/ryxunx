// SPDX-License-Identifier: GPL-2.0-only
// Read-only framework checks for the isolated Intel recovery guest.
// Keep device names, identifiers, addresses and nearby networks out of logs.
#if __has_include(<Foundation/Foundation.h>)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CoreWLAN/CoreWLAN.h>
#import <CoreBluetooth/CoreBluetooth.h>
#import <CoreGraphics/CoreGraphics.h>
#include <stdio.h>
#include <string.h>
#else
#include "probe_api.h"
#endif

extern int rx_probe_venus(void);

static int display_mode(void)
{
    CGDisplayModeRef mode=CGDisplayCopyDisplayMode(CGMainDisplayID());
    if (!mode) return 2;
    unsigned long w=CGDisplayModeGetPixelWidth(mode),h=CGDisplayModeGetPixelHeight(mode);
    double hz=CGDisplayModeGetRefreshRate(mode);
    printf("RX FRAMEWORK display pixels=%lux%lu points=%lux%lu reported_hz=%.3f\n",
           w,h,(unsigned long)CGDisplayModeGetWidth(mode),
           (unsigned long)CGDisplayModeGetHeight(mode),hz);
    CGDisplayModeRelease(mode);
    if (w!=2560 || h!=1600) return 3;
    if (!hz) return 4; /* CoreGraphics does not report a rate on every output. */
    return hz>=143.5 && hz<144.5 ? 0 : 5;
}

static int graphics(void)
{
    id<MTLDevice> gpu=MTLCreateSystemDefaultDevice();
    if (!gpu) {
        puts("RX FRAMEWORK Metal no default device");
        return 2;
    }
    id<MTLCommandQueue> queue=[gpu newCommandQueue];
    id<MTLBuffer> shared=[gpu newBufferWithLength:65536 options:MTLResourceStorageModeShared];
    if (!queue || !shared || ![shared contents]) {
        puts("RX FRAMEWORK Metal allocation failed");
        return 3;
    }
    const unsigned char patterns[]={0x53,0x9b,0x27};
    unsigned char *bytes=(unsigned char *)[shared contents];
    for (unsigned i=0;i<3;i++) {
        for (unsigned p=0;p<65536;p++) bytes[p]=0;
        id<MTLCommandBuffer> cmd=[queue commandBuffer];
        id<MTLBlitCommandEncoder> blit=[cmd blitCommandEncoder];
        if (!cmd || !blit) return 4;
        [blit fillBuffer:shared range:NSMakeRange(128,65280) value:patterns[i]];
        [blit endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        if ([cmd status]!=MTLCommandBufferStatusCompleted) return 5;
        for (unsigned p=0;p<65536;p++) {
            unsigned char expected=(p<128 || p>=65408)?0:patterns[i];
            if (bytes[p]!=expected) return 6;
        }
    }
    puts("RX FRAMEWORK Metal blits=3 verified=196608");
    return 0;
}

static int wireless(void)
{
    CWWiFiClient *client=[CWWiFiClient sharedWiFiClient];
    CWInterface *wifi=[client interfaceWithName:[NSString stringWithUTF8String:"en1"]];
    if (!wifi) {
        puts("RX FRAMEWORK CoreWLAN no en1");
        return 2;
    }
    int on=[wifi powerOn]?1:0;
    unsigned long channel=(unsigned long)[[wifi wlanChannel] channelNumber];
    printf("RX FRAMEWORK CoreWLAN en1=1 power=%d channel=%lu\n",on,channel);
    return on?0:3;
}

/* In the disposable VM compare event counters across the virtual USB
 * mouse and direct contact. Do not install a tap or log input contents. */
static int pointer(void)
{
    const CGEventSourceStateID sources[]={kCGEventSourceStateHIDSystemState,
                                          kCGEventSourceStateCombinedSessionState};
    for (unsigned i=0; i<2; i++) {
        CGEventSourceStateID src=sources[i];
        printf("RX FRAMEWORK pointer source=%s pressed=%d down=%u up=%u motion=%u drag=%u\n",
               i?"session":"hid",CGEventSourceButtonState(src,kCGMouseButtonLeft)?1:0,
               CGEventSourceCounterForEventType(src,kCGEventLeftMouseDown),
               CGEventSourceCounterForEventType(src,kCGEventLeftMouseUp),
               CGEventSourceCounterForEventType(src,kCGEventMouseMoved),
               CGEventSourceCounterForEventType(src,kCGEventLeftMouseDragged));
    }
    return 0;
}

@interface RXCentralObserver : NSObject<CBCentralManagerDelegate>
@end
static int stateSeen;
@implementation RXCentralObserver
- (void)centralManagerDidUpdateState:(CBCentralManager *)manager
{
    (void)manager;
    stateSeen=1;
}
@end

static int bluetooth(void)
{
    RXCentralObserver *observer=[RXCentralObserver new];
    CBCentralManager *central=[[CBCentralManager alloc] initWithDelegate:observer queue:NULL];
    if (!central) {
        puts("RX FRAMEWORK CoreBluetooth no manager");
        return 2;
    }
    for (unsigned i=0;i<60 && (!stateSeen || [central state]==CBManagerStateUnknown);i++)
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    printf("RX FRAMEWORK CoreBluetooth callback=%d state=%ld\n",stateSeen,(long)[central state]);
    return stateSeen && [central state]==CBManagerStatePoweredOn?0:3;
}

int main(int argc,char **argv)
{
    if (argc!=2) return 64;
    @autoreleasepool {
        int rc=64;
        if (!strcmp(argv[1],"metal")) rc=graphics();
        if (!strcmp(argv[1],"venus")) rc=rx_probe_venus();
        if (!strcmp(argv[1],"display")) rc=display_mode();
        if (!strcmp(argv[1],"wifi")) rc=wireless();
        if (!strcmp(argv[1],"pointer")) rc=pointer();
        if (!strcmp(argv[1],"ble")) rc=bluetooth();
        printf("RX FRAMEWORK result=%d\n",rc);
        return rc;
    }
}
