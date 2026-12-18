/* SPDX-License-Identifier: APSL-2.0 */
/* In-process transport double for failure paths only. */
#include <assert.h>
#include <string.h>
#include "venus_client.c"

uint32_t mach_task_self_=10;
enum failure { NONE, NO_DRIVER, NO_OPEN, IO_ERROR, ZERO_ID, CHANGED_ID, SHORT,
               TOO_LARGE, BAD_COUNT, BAD_MASK, BAD_CLOSE };
static enum failure failure;
static unsigned opened, attempts, closed, step;

void *IOServiceMatching(const char *name)
{
    assert(!strcmp(name,"XnuDrm"));
    return &attempts;
}
io_service_t IOServiceGetMatchingService(uint32_t port,void *dict)
{
    assert(!port && dict==&attempts);
    return failure==NO_DRIVER ? 0 : 30;
}
int IOObjectRelease(io_service_t svc)
{
    assert(svc==30);
    return 0;
}
int IOServiceOpen(io_service_t svc,uint32_t task,uint32_t type,io_connect_t *out)
{
    assert(svc==30 && task==10 && type==XNUDRM_CONNECT_TYPE);
    assert(!*out && opened==closed);
    ++attempts;
    if (failure==NO_OPEN) return 1;
    *out=100+(++opened);
    step=0;
    return 0;
}
int IOServiceClose(io_connect_t port)
{
    assert(port==100+opened && opened==closed+1);
    ++closed;
    return failure==BAD_CLOSE;
}
int IOConnectCallScalarMethod(io_connect_t port,uint32_t selector,const uint64_t *args,
                              uint32_t count,uint64_t *reply,uint32_t *size)
{
    assert(port==100+opened && !selector && count==4 && *size==1);
    assert(args[3]==sizeof(struct rx_venus_message) && args[1]<=args[3]);
    const struct rx_venus_message *in=(const void *)(uintptr_t)args[0];
    struct rx_venus_message *out=(void *)(uintptr_t)args[2];
    assert(in->header.client==(step?90+opened:0) && in->header.op==XNUDRM_IOCTL);
    if (failure==IO_ERROR) return 1;
    memcpy(out,in,args[1]);
    out->header.client=failure==ZERO_ID?0:90+opened;
    if (step && failure==CHANGED_ID) ++out->header.client;
    if (++step<=7) {
        assert(in->header.arg0==RX_VENUS_PARAM && in->payload.query.param==step);
        out->payload.query.out=step==7?16:1;
    } else if (step==8) {
        assert(in->header.arg0==RX_VENUS_CAPS);
        for (unsigned i=0;i<RX_VENUS_CAP_WORDS;i++) out->payload.caps.values[i]=i+1;
        if (failure==BAD_MASK && opened==2) ++out->payload.caps.values[18];
    } else {
        assert(step==9 && in->header.arg0==RX_VENUS_CONTEXT);
    }
    *reply=failure==SHORT?0:failure==TOO_LARGE?args[3]+1:args[1];
    if (failure==BAD_COUNT) *size=0;
    return 0;
}

int main(void)
{
    for (int i=NONE;i<=BAD_CLOSE;i++) {
        failure=(enum failure)i;
        opened=attempts=closed=0;
        int rc=rx_probe_venus();
        assert(!channel && closed==opened && (rc==0)==(failure==NONE));
        if (failure==NONE) assert(opened==3 && step==9);
        if (failure==NO_DRIVER) assert(attempts==0);
        if (failure==NO_OPEN) assert(attempts==1 && opened==0);
        if (failure==BAD_MASK) assert(opened==2);
    }
    printf("RX PASS user-client bounds, changed client ID, capability stability and close\n");
    return 0;
}
