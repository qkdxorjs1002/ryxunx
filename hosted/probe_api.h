/* SPDX-License-Identifier: GPL-2.0-only */
/* Narrow Intel declarations for the local LLVM build, no private API.
 * probe.m is also type-checked against the installed Apple SDK on a Mac. */
#ifndef RYXUNX_PROBE_API_H
#define RYXUNX_PROBE_API_H
#if !defined(__APPLE__) || !defined(__x86_64__) || !defined(__OBJC__)
#error Intel Darwin Objective-C required
#endif
#define NULL ((void*)0)
extern int puts(const char *);
extern int printf(const char *,...) __attribute__((format(printf,1,2)));
extern int strcmp(const char *,const char *);
typedef int CGEventSourceStateID;
typedef struct CGDisplayMode *CGDisplayModeRef;
extern unsigned int CGMainDisplayID(void);
extern CGDisplayModeRef CGDisplayCopyDisplayMode(unsigned int);
extern unsigned long CGDisplayModeGetPixelWidth(CGDisplayModeRef);
extern unsigned long CGDisplayModeGetPixelHeight(CGDisplayModeRef);
extern unsigned long CGDisplayModeGetWidth(CGDisplayModeRef);
extern unsigned long CGDisplayModeGetHeight(CGDisplayModeRef);
extern double CGDisplayModeGetRefreshRate(CGDisplayModeRef);
extern void CGDisplayModeRelease(CGDisplayModeRef);
enum { kCGEventSourceStateHIDSystemState=1, kCGEventSourceStateCombinedSessionState=0,
       kCGMouseButtonLeft=0, kCGEventLeftMouseDown=1, kCGEventLeftMouseUp=2,
       kCGEventMouseMoved=5, kCGEventLeftMouseDragged=6 };
extern _Bool CGEventSourceButtonState(CGEventSourceStateID,unsigned int);
extern unsigned int CGEventSourceCounterForEventType(CGEventSourceStateID,unsigned int);
typedef struct { unsigned long location,length; } NSRange;
static inline NSRange NSMakeRange(unsigned long offset,unsigned long size)
{
    return (NSRange){offset,size};
}
__attribute__((objc_root_class))
@interface NSObject
+ (instancetype)new;
+ (instancetype)alloc;
@end
@interface NSString : NSObject
+ (instancetype)stringWithUTF8String:(const char*)bytes;
@end
@interface NSDate : NSObject
+ (instancetype)dateWithTimeIntervalSinceNow:(double)seconds;
@end
@interface NSRunLoop : NSObject
+ (instancetype)currentRunLoop;
- (void)runUntilDate:(NSDate*)date;
@end

enum { MTLResourceStorageModeShared=0, MTLCommandBufferStatusCompleted=4 };
@protocol MTLBuffer
- (void*)contents;
@end
@protocol MTLBlitCommandEncoder
- (void)fillBuffer:(id<MTLBuffer>)buffer range:(NSRange)range value:(unsigned char)byte;
- (void)endEncoding;
@end
@protocol MTLCommandBuffer
- (id<MTLBlitCommandEncoder>)blitCommandEncoder;
- (void)commit;
- (void)waitUntilCompleted;
- (unsigned long)status;
@end
@protocol MTLCommandQueue
- (id<MTLCommandBuffer>)commandBuffer;
@end
@protocol MTLDevice
- (id<MTLCommandQueue>)newCommandQueue;
- (id<MTLBuffer>)newBufferWithLength:(unsigned long)length options:(unsigned long)options;
@end
extern id<MTLDevice> MTLCreateSystemDefaultDevice(void);

@interface CWChannel : NSObject
- (unsigned long)channelNumber;
@end
@interface CWInterface : NSObject
- (signed char)powerOn;
- (CWChannel*)wlanChannel;
@end
@interface CWWiFiClient : NSObject
+ (instancetype)sharedWiFiClient;
- (CWInterface*)interfaceWithName:(NSString*)name;
@end

@class CBCentralManager;
enum { CBManagerStateUnknown=0, CBManagerStatePoweredOn=5 };
@protocol CBCentralManagerDelegate
- (void)centralManagerDidUpdateState:(CBCentralManager*)central;
@end
@interface CBCentralManager : NSObject
- (instancetype)initWithDelegate:(id<CBCentralManagerDelegate>)delegate queue:(void*)queue;
- (long)state;
@end
#endif
