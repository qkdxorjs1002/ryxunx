// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the patched Objective-C classes. Only the C wire endpoint is a
// test double. The runner links all unused bridge functions to abort().
#include "metal-plugin.mm"
#include <cassert>

struct Xm2vDevice {};
struct Xm2vQueue {};
struct Xm2vCommandBuffer {
    std::atomic<bool> committed{false};
};
static std::atomic<int> live{0}, queues{0}, callbacks{0}, readers{0};
static std::atomic<bool> refuse{false};
static dispatch_semaphore_t arrived, resume;
static std::atomic<bool> gate{false};

extern "C" {
const char *xm2v_last_error() { return "test"; }
Xm2vQueue *xm2v_queue_new(Xm2vDevice *dev) {
    assert(dev);
    ++queues;
    return new Xm2vQueue;
}
void xm2v_queue_release(Xm2vQueue *p) { delete p; --queues; }
Xm2vCommandBuffer *xm2v_command_buffer_new(Xm2vQueue *q) {
    assert(q);
    if (refuse.exchange(false)) return nullptr;
    ++live;
    return new Xm2vCommandBuffer;
}
void xm2v_command_buffer_release(Xm2vCommandBuffer *p) { delete p; --live; }
bool xm2v_command_buffer_commit(Xm2vCommandBuffer *p) {
    bool already=p->committed.exchange(true);
    assert(!already);
    return true;
}
bool xm2v_command_buffer_wait_until_completed(Xm2vCommandBuffer *p,uint64_t) {
    assert(p->committed);
    ++readers;
    if (gate.load()) {
        dispatch_semaphore_signal(arrived);
        assert(!dispatch_semaphore_wait(resume,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC)));
    }
    return true;
}
uint32_t xm2v_command_buffer_status(const Xm2vCommandBuffer *p) {
    return p->committed ? MTLCommandBufferStatusCompleted : MTLCommandBufferStatusNotEnqueued;
}
size_t xm2v_command_buffer_error(const Xm2vCommandBuffer *,char *,size_t) { return 0; }
}

@interface RXDrawable : NSObject {
@public
    int order;
}
@end
@implementation RXDrawable
- (void)present { assert(order++ == 0); }
- (void)presentAtTime:(CFTimeInterval)t { assert(t==3.25 && order++ == 1); }
- (void)presentAfterMinimumDuration:(CFTimeInterval)t { assert(t==0.125 && order++ == 2); }
@end

static void take(dispatch_semaphore_t event) {
    assert(!dispatch_semaphore_wait(event,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC)));
}
static void runRound() {
    id device=[NSObject new];
    assert(!xcmDev_newCommandQueueMax(device,nullptr,0));
    assert(!xcmDev_newCommandQueueMax(device,nullptr,NSUIntegerMax));
    id<MTLCommandQueue> q=xcmDev_newCommandQueueMax(device,nullptr,1);
    assert(q);
    refuse=true;
    assert(![q commandBuffer]);
    @autoreleasepool {
        id<MTLCommandBuffer> abandoned=[q commandBuffer];
        assert(abandoned && abandoned.commandQueue==q);
    }
    assert(live==0);
    RXDrawable *probe=[RXDrawable new];
    id<MTLDrawable> drawable=(id<MTLDrawable>)probe;
    id<MTLCommandBuffer> cb=[q commandBuffer];
    assert(cb);
    [cb presentDrawable:drawable];
    [cb presentDrawable:drawable atTime:3.25];
    [cb presentDrawable:drawable afterMinimumDuration:0.125];
    assert(!probe->order);
    int before=callbacks.load();
    [cb addCompletedHandler:^(id<MTLCommandBuffer> complete) {
        assert(probe->order==3);
        [complete waitUntilCompleted];
        @autoreleasepool {
            // Capacity must be available to code running in a completion handler.
            id<MTLCommandBuffer> nested=[q commandBuffer];
            assert(nested);
        }
        ++callbacks;
    }];
    gate=true;
    [cb commit];
    dispatch_semaphore_t done=dispatch_semaphore_create(0);
    dispatch_queue_t pool=dispatch_get_global_queue(QOS_CLASS_DEFAULT,0);
    dispatch_async(pool,^{
        @autoreleasepool { [cb waitUntilCompleted]; }
        dispatch_semaphore_signal(done);
    });
    take(arrived);
    take(arrived);
    assert(callbacks.load()==before && !probe->order);
    gate=false;
    dispatch_semaphore_signal(resume);
    dispatch_semaphore_signal(resume);
    take(done);
    [cb waitUntilCompleted];
    assert(callbacks.load()==before+1 && probe->order==3);

    // A second release would incorrectly allow two outstanding buffers.
    @autoreleasepool {
        XcmCommandBuffer *last=(XcmCommandBuffer *)[q commandBuffer];
        assert(last && last->_rxPermit);
        assert(dispatch_semaphore_wait(last->_rxPermit,DISPATCH_TIME_NOW)!=0);
        [last commit]; // No user handlers. The permit must still be returned.
    }
    @autoreleasepool { assert([q commandBufferWithUnretainedReferences]); }
}
int main() {
    alarm(24);
    static Xm2vDevice fake;
    gXm2vDeviceOpened=&fake;
    arrived=dispatch_semaphore_create(0);
    resume=dispatch_semaphore_create(0);
    for (int n=0;n<24;++n) {
        @autoreleasepool { runRound(); }
        for (unsigned i=0; i<1000 && (live.load() || queues.load()); ++i) usleep(1000);
        assert(live==0 && queues==0);
    }
    assert(callbacks==24 && readers>=24*5);
    puts("RX PASS Metal queue 24 rounds capacity=1 waiters=2 presentations=72");
    return 0;
}
