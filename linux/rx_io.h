/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_RX_IO_H
#define RYXUNX_RX_IO_H
/* A transport for the x86 port of XNULinux's LINUX64 calls. All pointers
 * stop at the guest side of the transport. Host ownership begins after the
 * foreign CR3, stack, descriptors and interrupt state have been restored. */
#define RX_IO_PAGE 4096
#define RX_IO_PAGES 2
#define RX_IO_BYTES 4096
#define RX_IO_MAX_CALLS 72
#define RX_IO_VERSION 2
#ifndef __ASSEMBLY__
enum rx_io_call {
    RX_NET_SEND = 816, RX_NET_RECV = 817, RX_INPUT_READ = 818,
    RX_DISK_RW = 820, RX_DISK_SIZE = 821, RX_DISK_SYNC = 823
};
enum rx_io_state { RX_IO_IDLE, RX_IO_WAIT, RX_IO_REPLY, RX_IO_COMPLETE };
/* The peer and the FKI bounce window must never alias. */
struct rx_frame {
    unsigned int op, length;
    long long result;
    unsigned char payload[1520];
};
struct rx_io {
    unsigned int version, state, op, write;
    unsigned long long sequence, session, offset, length;
    long long result;
    unsigned long long reserved;
    unsigned char data[RX_IO_BYTES];
    struct rx_frame frame;
};
_Static_assert(sizeof(struct rx_frame) == 1536, "peer frame layout");
_Static_assert(sizeof(struct rx_io) == 64 + RX_IO_BYTES + sizeof(struct rx_frame), "wire layout");
_Static_assert(sizeof(struct rx_io) <= RX_IO_PAGES * RX_IO_PAGE, "window bounds");

static inline int rx_pending(const struct rx_io *io, unsigned long long session,
                             unsigned long long seq)
{
    return session && seq && seq <= RX_IO_MAX_CALLS &&
           io->version == RX_IO_VERSION && io->state == RX_IO_WAIT &&
           io->session == session && io->sequence == seq &&
           !io->write && !io->result && !io->reserved;
}

/* This lab has exactly one read-only GPT device and no other disk handles. */
static inline int rx_read_request(const struct rx_io *io, unsigned long long session,
                                  unsigned long long seq, unsigned long long bytes)
{
    if (!rx_pending(io,session,seq)) return 0;
    if (io->op == RX_DISK_SIZE)
        return seq == 1 && !io->offset && !io->length;
    if (io->op == RX_DISK_SYNC)
        return seq > 1 && !io->offset && !io->length;
    return io->op == RX_DISK_RW && seq > 1 && io->length && io->length <= RX_IO_BYTES &&
           !((io->offset | io->length) & 511) && io->offset <= bytes &&
           io->length <= bytes - io->offset;
}

static inline int rx_device_request(const struct rx_io *io, unsigned long long session,
                                    unsigned long long seq)
{
    if (!rx_pending(io,session,seq) || io->offset || !io->length || io->length > RX_IO_BYTES)
        return 0;
    if (io->op == RX_INPUT_READ)
        return io->length % 8 == 0;
    return (io->op == RX_NET_SEND || io->op == RX_NET_RECV) &&
           io->length >= 14 && io->length <= 1518;
}
#endif
#endif
