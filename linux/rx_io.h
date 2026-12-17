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
#define RX_IO_VERSION 4
/* Fixed guest-only VA. The separate message area is mapped RW and NX.
 * No guest pointer, task identity or callback travels to the host service. */
#define RX_RPC_BASE 0xffffff0101000000ULL
#define RX_RPC_BYTES ((8UL<<20)+4096UL)
#ifndef __ASSEMBLY__
#include "rx_venus.h"
#include "rx_submit.h"
enum rx_io_call {
    RX_NET_SEND = 816, RX_NET_RECV = 817, RX_INPUT_READ = 818,
    RX_DISK_RW = 820, RX_DISK_SIZE = 821, RX_DISK_SYNC = 823, RX_CHAN_CALL = 824,
    RX_HOST_CALL = 830
};
enum rx_channel_op { RX_CHAN_OPEN, RX_CHAN_CLOSE, RX_CHAN_READ, RX_CHAN_WRITE, RX_CHAN_STATE };
#define RX_CHAN_SLOT 1u
#define RX_CHAN_EVENT (1u << RX_CHAN_SLOT)
enum rx_att_op { RX_ATT_BEGIN = 1, RX_ATT_RECEIVE, RX_ATT_CLOSE };
struct rx_att_status {
    unsigned int version, phase, replies, notifications, percent, disconnected;
};
struct rx_att {
    struct rx_att_status report;
    unsigned int command, events;
    unsigned long long available, room;
    unsigned int protocol_error, reserved;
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
    union {
        struct rx_frame frame;
        struct rx_att att;
        struct rx_venus_status venus;
        struct rx_exec_state submit;
    };
};
_Static_assert(sizeof(struct rx_frame) == 1536, "peer frame layout");
_Static_assert(sizeof(struct rx_venus_status) == 48, "GPU properties layout");
_Static_assert(sizeof(struct rx_exec_header)==40 && sizeof(struct rx_exec_args)==64 &&
               sizeof(struct rx_exec_state)==16 && RX_EXEC_LIMIT<=RX_RPC_BYTES, "GPU submit layout");
_Static_assert(sizeof(struct rx_att_status)==24 && sizeof(struct rx_att)==56, "ATT report layout");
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

/* The normal host console owns channel 0. The PE has exactly one
 * application stream and may issue only requests for this stream. */
static inline int rx_stream_request(const struct rx_io *io, unsigned long long session,
                                    unsigned long long seq)
{
    if (!rx_pending(io,session,seq) || io->op != RX_CHAN_CALL ||
        io->att.protocol_error || io->att.reserved ||
        (io->offset >> 32) != RX_CHAN_SLOT || io->att.available || io->att.room) return 0;
    switch ((unsigned int)io->offset) {
    case RX_CHAN_OPEN: case RX_CHAN_CLOSE: case RX_CHAN_STATE:
        return io->length == 0;
    case RX_CHAN_READ: case RX_CHAN_WRITE:
        return io->length && io->length <= RX_IO_BYTES;
    default: return 0;
    }
}
/* offset is the maximum reply length, length is the complete request.
 * The call service copies the request before publishing any reply. */
static inline int rx_rpc_request(const struct rx_io *io, unsigned long long session,
                                 unsigned long long seq)
{
    return rx_pending(io,session,seq) && io->op==RX_HOST_CALL &&
           io->length && io->length<=RX_RPC_BYTES && io->offset && io->offset<=RX_RPC_BYTES;
}
#endif
#endif
