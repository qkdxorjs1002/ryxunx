/* SPDX-License-Identifier: APSL-2.0 */
/* A single-threaded Intel macOS application client for our XnuDrm service.
 * Exercise the actual user-client ABI independently of Metal enumeration.
 * No externally provided command, scalar, path, or address is accepted. */
#include <stdint.h>
#if __has_include(<IOKit/IOKitLib.h>)
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <stdio.h>
#else
typedef uint32_t io_service_t, io_connect_t;
extern uint32_t mach_task_self_;
#define mach_task_self() mach_task_self_
extern void *IOServiceMatching(const char *);
extern io_service_t IOServiceGetMatchingService(uint32_t, void *);
extern int IOObjectRelease(io_service_t);
extern int IOServiceOpen(io_service_t,uint32_t,uint32_t,io_connect_t *);
extern int IOServiceClose(io_connect_t);
extern int IOConnectCallScalarMethod(io_connect_t,uint32_t,const uint64_t *,
                                     uint32_t,uint64_t *,uint32_t *);
extern int printf(const char *,...) __attribute__((format(printf,1,2)));
#endif
#include "ryxunx_venus.h"

_Static_assert(sizeof(struct xnudrm_hdr)==40 && sizeof(struct rx_venus_message)==224,
               "Unexpected XnuDrm ABI");
static io_connect_t channel;

static long submit(const void *request, unsigned long length, void *reply, unsigned long max)
{
    if (!channel || length<sizeof(struct xnudrm_hdr) ||
        length>sizeof(struct rx_venus_message) || max!=sizeof(struct rx_venus_message))
        return -22;
    const struct xnudrm_hdr *h=request;
    if (h->op!=XNUDRM_IOCTL || (h->arg0!=RX_VENUS_PARAM &&
        h->arg0!=RX_VENUS_CAPS && h->arg0!=RX_VENUS_CONTEXT)) return -22;
    const uint64_t args[4]={(uintptr_t)request,length,(uintptr_t)reply,max};
    uint64_t result=0;
    uint32_t count=1;
    int rc=IOConnectCallScalarMethod(channel,0,args,4,&result,&count);
    if (rc) {
        printf("RX FRAMEWORK Venus request error=0x%x\n",(unsigned)rc);
        return -5;
    }
    if (count!=1 || result<sizeof(struct xnudrm_hdr) || result>max) return -71;
    return (long)result;
}

int rx_probe_venus(void)
{
    /* OPEN and CLOSE belong to IOServiceOpen and IOServiceClose.
     * Each new connection must create its own renderer context. */
    unsigned int reference=0;
    for (unsigned round=0; round<3; ++round) {
        io_service_t service=IOServiceGetMatchingService(0,IOServiceMatching("XnuDrm"));
        if (!service) {
            printf("RX FRAMEWORK Venus service missing\n");
            return 2;
        }
        int rc=IOServiceOpen(service,mach_task_self(),XNUDRM_CONNECT_TYPE,&channel);
        IOObjectRelease(service);
        if (rc || !channel) {
            printf("RX FRAMEWORK Venus open error=0x%x\n",(unsigned)rc);
            return 3;
        }
        struct rx_venus_message req={0},rep={0};
        struct rx_venus_status status={.version=RX_VENUS_VERSION};
        rc=rx_venus_query(submit,&status,&req,&rep,0);
        int closed=IOServiceClose(channel);
        channel=0;
        if (rc || closed || status.calls!=RX_VENUS_CALLS-2 ||
            status.context!=RX_VENUS_ID || (round && status.mask_hash!=reference)) {
            printf("RX FRAMEWORK Venus error=%d close=0x%x requests=%u\n",rc,
                   (unsigned)closed,status.calls);
            return 4;
        }
        reference=status.mask_hash;
        printf("RX FRAMEWORK Venus open=%u queries=%u wire=%u protocol=%u context=%u closed=1\n",
               round+1,status.calls,status.wire,status.protocol,status.context);
    }
    return 0;
}
