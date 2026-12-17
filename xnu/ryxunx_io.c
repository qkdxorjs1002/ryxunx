// SPDX-License-Identifier: APSL-2.0
/* Host calls used by XNULinux's XnuDisk, XnuEthernet and XnuInput.
 * This early port permits one synchronous PE transaction at a time.
 * The guest owns all memory referred to by the linux64 request objects. */
#include "ryxunx_io.h"
_Static_assert(LINUX64_ABI_VERSION == 8, "review the LINUX64 transport");
_Static_assert(sizeof(struct linux64_input_event) == 8, "input wire format");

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
