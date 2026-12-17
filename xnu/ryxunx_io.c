// SPDX-License-Identifier: APSL-2.0
/* Host calls used by XNULinux's disk, Ethernet, input, channel and GPU drivers.
 * This early port permits one synchronous PE transaction at a time.
 * The guest owns all memory referred to by the linux64 request objects. */
#include "ryxunx_io.h"
_Static_assert(LINUX64_ABI_VERSION == 8, "review the LINUX64 transport");
_Static_assert(sizeof(struct linux64_input_event) == 8, "input wire format");
_Static_assert(sizeof(struct linux64_hostcall_req) == 40, "message ABI");

enum { RX_IO_ENXIO = 6, RX_IO_EINVAL = 22, RX_IO_ENODEV = 19, RX_IO_EIO = 5 };
static unsigned int rx_io_active;
#if defined(RX_TEST_IO)
extern int rx_io_native_test(unsigned int, void *);
#define RX_INVOKE rx_io_native_test
#else
#define RX_INVOKE ((rx_io_method)RX_IO_GATE)
#endif

/* This entry is internal to the measured development image. It is NOT
 * added to the kext interface. A hardware boot has no host service. */
__attribute__((used, noinline)) static int
rx_fki_io_activate(unsigned int abi, unsigned int active)
{
    if (abi != LINUX64_ABI_VERSION || active > 1 || active == rx_io_active) {
        return -RX_IO_EINVAL;
    }
    rx_io_active = active;
    return 0;
}

uint64_t
linux64_disk_size(void)
{
    uint64_t size = 0;
    if (!rx_io_active || RX_INVOKE(LINUX64_CALL_DISK_SIZE, &size)) {
        return 0;
    }
    return size;
}

long
linux64_disk_rw(int write, void *buffer, unsigned long length, unsigned long offset)
{
    if (!rx_io_active) {
        return -RX_IO_ENXIO;
    }
    if (!buffer || !length || offset > ~0UL - length || (write != 0 && write != 1) ||
        length > (~0UL >> 1) || (uintptr_t)buffer > ~(uintptr_t)0 - length) {
        return -RX_IO_EINVAL;
    }
    unsigned long done = 0;
    while (done < length) {
        unsigned long part = length - done;
        if (part > RX_IO_LIMIT) {
            part = RX_IO_LIMIT;
        }
        struct linux64_rw_req q = {
            .write = (uint64_t)write, .off = offset + done, .len = part,
            .buf = (unsigned char *)buffer + done, .result = -RX_IO_EIO
        };
        if (RX_INVOKE(LINUX64_CALL_DISK_RW, &q) || q.result > (long)part) {
            return -RX_IO_EIO;
        }
        if (q.result < 0) {
            return (long)q.result;
        }
        done += (unsigned long)q.result;
        if (q.result != (long)part) {
            break;
        }
    }
    return (long)done;
}

long
linux64_disk_sync(void)
{
    int64_t result = -RX_IO_EIO;
    if (!rx_io_active) {
        return -RX_IO_ENXIO;
    }
    return RX_INVOKE(LINUX64_CALL_DISK_SYNC, &result) ? -RX_IO_EIO : (long)result;
}

static long
buffer_call(unsigned int op, void *data, unsigned long length)
{
    struct linux64_buf_req q = { .buf = data, .len = length, .result = -RX_IO_EIO };
    if (!rx_io_active) {
        return -RX_IO_ENODEV;
    }
    if (!data || !length || length > RX_IO_LIMIT) {
        return -RX_IO_EINVAL;
    }
    if (RX_INVOKE(op, &q) || q.result > (long)length) {
        return -RX_IO_EIO;
    }
    return (long)q.result;
}

long
linux64_net_send(const void *frame, unsigned long length)
{
    if (length < 14 || length > 1518) {
        return 0;
    }
    long result = buffer_call(LINUX64_CALL_NET_SEND, (void *)(uintptr_t)frame, length);
    return result == (long)length ? result : 0;
}

long
linux64_net_recv(void *buffer, unsigned long length)
{
    long result = buffer_call(LINUX64_CALL_NET_RECV, buffer, length);
    return result >= 14 && result <= 1518 ? result : 0;
}

long
linux64_input_read(void *buffer, unsigned long length)
{
    const unsigned long record = sizeof(struct linux64_input_event);
    length -= length % record;
    long result = buffer_call(LINUX64_CALL_INPUT_READ, buffer, length);
    return result > 0 && (unsigned long)result % record ? -RX_IO_EIO : result;
}

/* The x86 PE serializes I/O, event delivery and close on its boot CPU.
 * Neither a handler nor its argument crosses into the Linux mailbox.
 * Callbacks run on the resumed guest stack, never in a Linux interrupt. */
_Static_assert(LINUX64_CHANNELS == 2 && sizeof(struct linux64_chan_req) == 48,
               "review XnuChan API");
static linux64_chan_handler_t rx_chan_handler;
static void *rx_chan_context;

static long
rx_chan_request(struct linux64_chan_req *q)
{
    if (!rx_io_active) return -RX_IO_ENXIO;
    if (q->chan >= LINUX64_CHANNELS) return -RX_IO_EINVAL;
    if (!q->chan) return -16; /* channel zero belongs to the console */
    q->result = -RX_IO_EIO;
    if (RX_INVOKE(LINUX64_CALL_CHAN,q)) return -RX_IO_EIO;
    return (long)q->result;
}

int
linux64_chan_open(unsigned int channel, linux64_chan_handler_t handler, void *arg)
{
    if (channel >= LINUX64_CHANNELS || !handler) return -RX_IO_EINVAL;
    if (rx_chan_handler || !channel) return -16; /* EBUSY */
    struct linux64_chan_req q = {.chan=channel, .op=LINUX64_CHAN_OP_OPEN};
    long rc = rx_chan_request(&q);
    if (rc > 0 || rc < -4095) return -RX_IO_EIO;
    if (rc == 0) {
        rx_chan_context = arg;
        rx_chan_handler = handler;
    }
    return (int)rc;
}

void
linux64_chan_close(unsigned int channel)
{
    if (!rx_io_active || channel != 1 || !rx_chan_handler) return;
    struct linux64_chan_req q = {.chan=channel, .op=LINUX64_CHAN_OP_CLOSE};
    rx_chan_handler = 0;
    rx_chan_context = 0;
    (void)rx_chan_request(&q);
}

__attribute__((used,noinline)) static unsigned int
rx_fki_chan_dispatch(unsigned int events)
{
    if (!rx_io_active || !rx_chan_handler || !(events & LINUX64_EVENT_CHAN(1))) return 0;
    rx_chan_handler(rx_chan_context);
    return LINUX64_EVENT_CHAN(1);
}

static long
rx_channel_bytes(unsigned int channel, unsigned int op, void *data, unsigned long size)
{
    if (!rx_chan_handler || channel != 1) return -RX_IO_ENXIO;
    if (!size) return 0;
    if (!data || (uintptr_t)data > ~(uintptr_t)0 - size) return -RX_IO_EINVAL;
    /* The byte stream permits partial transfers. Do not block the PE if
     * the device closes or if this request is larger than the window. */
    unsigned long length = size > RX_IO_LIMIT ? RX_IO_LIMIT : size;
    struct linux64_chan_req q = {.chan=channel, .op=op, .buf=data, .len=length};
    long rc = rx_chan_request(&q);
    return rc > (long)length || rc < -4095 ? -RX_IO_EIO : rc;
}

long
linux64_chan_read(unsigned int channel, void *data, unsigned long size)
{
    return rx_channel_bytes(channel,LINUX64_CHAN_OP_READ,data,size);
}

long
linux64_chan_write(unsigned int channel, const void *data, unsigned long size)
{
    return rx_channel_bytes(channel,LINUX64_CHAN_OP_WRITE,(void *)(uintptr_t)data,size);
}

unsigned int
linux64_chan_state(unsigned int channel, unsigned long *in, unsigned long *out)
{
    if (!in || !out) return 0;
    *in = *out = 0;
    if (!rx_chan_handler || channel != 1) return 0;
    struct linux64_chan_req q = {.chan=channel, .op=LINUX64_CHAN_OP_STATE};
    long rc = rx_chan_request(&q);
    if (rc < 0 || (rc & ~(long)(LINUX64_CHAN_OPEN | LINUX64_CHAN_HUP)) ||
        ((rc & LINUX64_CHAN_HUP) && q.out)) return 0;
    *in = q.in;
    *out = q.out;
    return (unsigned int)rc;
}

/* The complete message, including the DRM header, is one transaction.
 * The service protocol belongs to the caller. The kernel bounds both
 * buffers even when the caller is another kernel component. */
long
linux64_hostcall(const void *request, unsigned long len, void *reply, unsigned long max)
{
    if (!rx_io_active) return -RX_IO_ENXIO;
    if (!request || !reply || !len || !max ||
        (uintptr_t)request > ~(uintptr_t)0 - len ||
        (uintptr_t)reply > ~(uintptr_t)0 - max) return -RX_IO_EINVAL;
    if (len > RX_HOSTCALL_LIMIT || max > RX_HOSTCALL_LIMIT) return -90; /* EMSGSIZE on Linux */
    struct linux64_hostcall_req q = {
        .req=request, .len=len, .reply=reply, .max=max, .result=-RX_IO_EIO
    };
    if (RX_INVOKE(LINUX64_CALL_HOSTCALL, &q) || q.req != request || q.reply != reply ||
        q.len != len || q.max != max || q.result < -4095 || q.result > (long)max)
        return -RX_IO_EIO;
    return (long)q.result;
}
