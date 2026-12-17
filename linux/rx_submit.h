/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_SUBMIT_H
#define RYXUNX_SUBMIT_H
/* A restricted XNUDRM_IOCTL transaction for a VM render file. Only the
 * command stream crosses the PE boundary. Memory ownership, mappings and
 * sync file descriptors stay in the Linux process owning that file. */
#define RX_EXEC_MAGIC 0x4d52444eu
#define RX_EXEC_IOCTL 3u
#define RX_EXEC_OPERATION 0x42u
#define RX_EXEC_RING 4u
#define RX_EXEC_FENCE 2u
#define RX_EXEC_MAX (8u<<20)
struct rx_exec_header {
    unsigned int magic, op, client;
    int status;
    unsigned long long arg0, arg1;
    unsigned int payload_len, pad;
};
struct rx_exec_args {
    unsigned int flags, size;
    unsigned long long command, handles;
    unsigned int num_handles;
    int fence;
    unsigned int ring_idx, stride, num_in, num_out;
    unsigned long long in_sync, out_sync;
};
struct rx_exec_message {
    struct rx_exec_header h;
    struct rx_exec_args a;
};
struct rx_exec_state {
    unsigned int bytes, token;
    int status;
    unsigned int completed;
};
#define RX_EXEC_LIMIT (RX_EXEC_MAX+sizeof(struct rx_exec_header))

static inline int rx_exec_valid(const struct rx_exec_message *p, unsigned long length)
{
    if (length<sizeof(*p) || length>RX_EXEC_LIMIT) return 0;
    const struct rx_exec_header *h=&p->h;
    const struct rx_exec_args *a=&p->a;
    return h->magic==RX_EXEC_MAGIC && h->op==RX_EXEC_IOCTL && h->arg0==RX_EXEC_OPERATION &&
           !h->status && h->client && !h->arg1 && !h->pad && h->payload_len==length-sizeof(*h) &&
           a->size==length-sizeof(*p) && !(a->size&3u) &&
           /* A signal-only batch has no command stream. The output
            * fence still orders all prior work on this ring. */
           (a->size ? a->command==sizeof(*a) : (!a->command && (a->flags&RX_EXEC_FENCE))) &&
           (a->flags==RX_EXEC_RING || a->flags==(RX_EXEC_RING|RX_EXEC_FENCE)) &&
           a->ring_idx<64 && a->fence==-1 && !a->handles && !a->num_handles &&
           !a->stride && !a->num_in && !a->num_out && !a->in_sync && !a->out_sync;
}

/* The test transport acknowledges an existing, process-owned DRM file.
 * No kernel pointer, DMA address, host fd or input data in the ack. */
static inline int rx_exec_ack(const struct rx_exec_header *r, unsigned int token)
{
    return token && r->magic==RX_EXEC_MAGIC && r->op==RX_EXEC_IOCTL &&
           r->client==token && r->arg0==RX_EXEC_OPERATION && !r->arg1 &&
           !r->payload_len && !r->pad && r->status<=0 && r->status>=-4095;
}
#endif
