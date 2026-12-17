// SPDX-License-Identifier: APSL-2.0
/* The caller sees synchronous linux64 requests. The Linux side receives
 * only a checked, fixed-width request and one bounded bounce buffer. */
#include <stdint.h>
#include <stddef.h>
#include "io.h"
#include "rx_linked.h"
#include "../ryxunx_io.h"
#if RX_HAS_MEMORY
#include "ram.h"
_Static_assert(RX_IO_BYTES == RX_RAM_PAGE_BYTES, "GPT transfer window");
#endif
_Static_assert(RX_IO_LIMIT == RX_IO_BYTES, "bounce window size");
_Static_assert(RX_IO_GATE == RX_PLATFORM + RX_PLATFORM_TEXT - RX_IO_PAGE, "service page");
#if RX_HAS_HOSTCALL
#define RX_VENUS_CODE __attribute__((section(".hostcall.venus")))
#include "../ryxunx_venus.h"
_Static_assert(RX_HOSTCALL_LIMIT == RX_RPC_BYTES && (int)LINUX64_CALL_HOSTCALL == RX_HOST_CALL,
               "host service ABI");
#ifdef RX_TEST_IO
static unsigned char rx_rpc_buffer[RX_RPC_BYTES];
#else
#define rx_rpc_buffer ((unsigned char *)RX_RPC_BASE)
#endif
/* Keep the measured Mach-O entry at the actual call boundary. The
 * protocol code receives an ordinary C function, never a raw kernel
 * address for interprocedural specialization. */
static long venus_send(const void *request, unsigned long len, void *reply, unsigned long max)
{
    return ((__typeof__(&linux64_hostcall))RX_XNU_linux64_hostcall)(request,len,reply,max);
}
__attribute__((section(".hostcall.venus"),noinline))
static void venus_probe(struct rx_venus_status *report)
{
    rx_venus_probe(venus_send,report);
}

/* The request is already in the dedicated NX transfer window. Revalidate
 * the pointer-free command there, then pass a small ACK back on our stack.
 * A kernel CPU never dereferences the render process's address space. */
__attribute__((section(".hostcall.submit"),noinline))
static void venus_submit(struct rx_exec_state *s)
{
    const struct rx_exec_message *p=(const void *)rx_rpc_buffer;
    struct rx_exec_header ack;
    if (s->completed || s->status || !rx_exec_valid(p,s->bytes) || s->token!=p->h.client) {
        s->status=-22;
        return;
    }
    long n=venus_send(p,s->bytes,&ack,sizeof(ack));
    s->status=n<0 ? (int)n : n!=(long)sizeof(ack) || !rx_exec_ack(&ack,s->token) ? -71 : ack.status;
    s->completed=1;
}
#endif
#if RX_HAS_CHANNEL
_Static_assert((int)LINUX64_CALL_CHAN == RX_CHAN_CALL &&
               (int)LINUX64_CHAN_OP_OPEN == RX_CHAN_OPEN &&
               (int)LINUX64_CHAN_OP_CLOSE == RX_CHAN_CLOSE &&
               (int)LINUX64_CHAN_OP_READ == RX_CHAN_READ &&
               (int)LINUX64_CHAN_OP_WRITE == RX_CHAN_WRITE &&
               (int)LINUX64_CHAN_OP_STATE == RX_CHAN_STATE &&
               LINUX64_EVENT_CHAN(1) == RX_CHAN_EVENT, "channel ABI");
#endif

_Static_assert(LINUX64_ABI_VERSION == 8, "review LINUX64 call protocol");
_Static_assert((int)LINUX64_CALL_DISK_RW == RX_DISK_RW &&
               (int)LINUX64_CALL_DISK_SIZE == RX_DISK_SIZE &&
               (int)LINUX64_CALL_DISK_SYNC == RX_DISK_SYNC, "disk call numbers");
_Static_assert((int)LINUX64_CALL_NET_RECV == RX_NET_RECV &&
               (int)LINUX64_CALL_NET_SEND == RX_NET_SEND &&
               (int)LINUX64_CALL_INPUT_READ == RX_INPUT_READ, "device call numbers");
struct rx_context {
    uintptr_t parent, child;
    struct rx_io *wire;
    struct rx_boot_record *record;
    uint64_t session, sequence;
    unsigned int phase;
};
_Static_assert(offsetof(struct rx_context, child) == 8, "cooperative stack layout");
extern int rx_coop_step(struct rx_context *);
extern void rx_coop_yield(struct rx_context *);
static struct rx_context ctx;

static long issue(unsigned int op, uint64_t pos, uint64_t size)
{
    struct rx_io *w = ctx.wire;
    uint64_t seq = ++ctx.sequence;
    if (!ctx.parent || seq > RX_IO_MAX_CALLS ||
        size > (op == RX_HOST_CALL ? RX_RPC_BYTES : RX_IO_BYTES))
        return -1;
    w->version = RX_IO_VERSION;
    w->op = op;
    w->write = 0;
    w->offset = pos;
    w->length = size;
    w->sequence = seq;
    w->session = ctx.session;
    w->reserved = w->result = 0;
    w->state = RX_IO_WAIT;
#if RX_HAS_THREADS
    if (((int (*)(void))RX_XNU_rx_fki_thread_yield)()) return -1;
#else
    rx_coop_yield(&ctx);
#endif
    if (w->state != RX_IO_REPLY || w->op != op || w->version != RX_IO_VERSION ||
        w->write || w->offset != pos || w->length != size || w->sequence != seq ||
        w->session != ctx.session || w->reserved)
        return -1;
    return w->result;
}

/* XnuDisk probes the two possible block sizes with 8-byte reads. Keep the
 * FKI transport sector-aligned without forcing that restriction on IOKit. */
static long disk_bytes(void *buffer, uint64_t size, uint64_t offset)
{
    if (!buffer || !size || size > RX_IO_BYTES || offset > UINT64_MAX - size)
        return -1;
    uint64_t done = 0;
    while (done < size) {
        uint64_t start = offset + done;
        unsigned int skip = start & 511;
        unsigned int part = size - done;
        if (part > RX_IO_BYTES - skip) part = RX_IO_BYTES - skip;
        unsigned int transfer = (part+skip+511)&~511U;
        if (issue(LINUX64_CALL_DISK_RW,start-skip,transfer) != transfer) return -1;
        for (unsigned int i=0; i<part; ++i)
            ((unsigned char *)buffer)[done+i] = ctx.wire->data[skip+i];
        done += part;
    }
    return (long)done;
}

/* All arguments are guest pointers. Only issue() can yield to the Linux
 * request loop and it serializes numbers into the shared window. */
__attribute__((section(".hostcall"),used,noinline))
int rx_io_gate(unsigned int op, void *request)
{
    if (!ctx.parent || !ctx.wire || !request) return -1;
    switch (op) {
#if RX_HAS_HOSTCALL
    case LINUX64_CALL_HOSTCALL: {
        struct linux64_hostcall_req *q=request;
        if ((ctx.phase!=RX_REQUEST_DRM && ctx.phase!=RX_REQUEST_SUBMIT) || !q->req || !q->reply ||
            !q->len || !q->max || q->len>RX_RPC_BYTES || q->max>RX_RPC_BYTES) return -1;
        if (ctx.phase==RX_REQUEST_SUBMIT) {
            if (q->req!=rx_rpc_buffer || q->len!=ctx.wire->submit.bytes ||
                q->max!=sizeof(struct rx_exec_header)) return -1;
        } else {
            for (unsigned long i=0; i<q->len; ++i)
                rx_rpc_buffer[i]=((const unsigned char *)q->req)[i];
        }
        q->result=issue(op,q->max,q->len);
        if (q->result>(long)q->max || q->result< -4095) return -1;
        for (long i=0; i<q->result; ++i)
            ((unsigned char *)q->reply)[i]=rx_rpc_buffer[i];
        return 0;
    }
#endif
#if RX_HAS_CHANNEL
    case LINUX64_CALL_CHAN: {
        struct linux64_chan_req *q = request;
        struct rx_io *io = ctx.wire;
        int data = q->op == RX_CHAN_READ || q->op == RX_CHAN_WRITE;
        if (ctx.phase != RX_REQUEST_CHANNEL || q->chan != RX_CHAN_SLOT ||
            q->op > RX_CHAN_STATE || q->len > RX_IO_BYTES ||
            (data ? (!q->buf || !q->len) : (q->buf || q->len))) return -1;
        if (q->op == RX_CHAN_WRITE)
            for (unsigned i=0; i<q->len; ++i)
                io->data[i] = ((unsigned char *)q->buf)[i];
        io->att.available = io->att.room = 0;
        q->result = issue(op,((uint64_t)q->chan<<32)|q->op,q->len);
        if (q->op == RX_CHAN_STATE) {
            q->in = io->att.available;
            q->out = io->att.room;
        } else if (q->result > (long)q->len) return -1;
        if (q->op == RX_CHAN_READ && q->result > 0)
            for (long i=0; i<q->result; ++i)
                ((unsigned char *)q->buf)[i] = io->data[i];
        return 0;
    }
#endif
    case LINUX64_CALL_DISK_SIZE: {
        long size = issue(op,0,0);
        if (size <= 0) return -1;
        *(uint64_t *)request = (uint64_t)size;
        return 0;
    }
    case LINUX64_CALL_DISK_RW: {
        struct linux64_rw_req *q = request;
        if (q->write) q->result = -30; /* read-only VM drive */
        else q->result = disk_bytes(q->buf,q->len,q->off);
        return 0;
    }
    case LINUX64_CALL_DISK_SYNC:
        *(int64_t *)request = issue(op,0,0);
        return 0;
    case LINUX64_CALL_NET_SEND:
    case LINUX64_CALL_NET_RECV:
    case LINUX64_CALL_INPUT_READ: {
        struct linux64_buf_req *q = request;
        if (!q->buf || !q->len || q->len > RX_IO_BYTES) return -1;
        if (op == LINUX64_CALL_NET_SEND)
            for (unsigned i=0; i<q->len; ++i)
                ctx.wire->data[i] = ((unsigned char *)q->buf)[i];
        q->result = issue(op,0,q->len);
        if (q->result > (long)q->len) return -1;
        if (op != LINUX64_CALL_NET_SEND && q->result > 0)
            for (long i=0; i<q->result; ++i)
                ((unsigned char *)q->buf)[i] = ctx.wire->data[i];
        return 0;
    }
    default:
        return -1;
    }
}

static long disk_read(void *buffer, uint64_t size, uint64_t offset)
{
#if RX_HAS_IO
    return ((__typeof__(&linux64_disk_rw))RX_XNU_linux64_disk_rw)(0,buffer,size,offset);
#else
    return disk_bytes(buffer,size,offset);
#endif
}

static uint32_t word(const unsigned char *data)
{
    uint32_t value;
    __builtin_memcpy(&value,data,sizeof(value));
    return value;
}

static uint64_t quad(const unsigned char *data)
{
    uint64_t value;
    __builtin_memcpy(&value,data,sizeof(value));
    return value;
}

static uint32_t crc_update(uint32_t crc, const unsigned char *data, unsigned int length)
{
    for (unsigned int i=0; i<length; ++i) {
        crc ^= data[i];
        for (unsigned bit=0; bit<8; ++bit)
            crc = (crc>>1) ^ (0xedb88320U & -(crc&1));
    }
    return crc;
}

static int good_header(const unsigned char *h, uint64_t here, uint64_t other)
{
    static const unsigned char magic[8] = {'E','F','I',' ','P','A','R','T'};
    static const unsigned char zero[4] = {};
    for (unsigned i=0; i<8; i++)
        if (h[i]!=magic[i]) return 0;
    unsigned int length = word(h+12);
    if (length < 92 || length > 512 || word(h+8) != 65536 || word(h+20) ||
        quad(h+24) != here || quad(h+32) != other)
        return 0;
    uint32_t crc = crc_update(~0U,h,16);
    crc = crc_update(crc,zero,4);
    return ~crc_update(crc,h+20,length-20) == word(h+16);
}

static int table_crc(uint64_t lba, unsigned int bytes, uint32_t expected)
{
#if RX_HAS_MEMORY
    unsigned char *block = rx_guest_page(rx_pages.fragment);
#else
    unsigned char block[RX_IO_BYTES];
#endif
    uint32_t crc = ~0U;
    while (bytes) {
        unsigned part = bytes > RX_IO_BYTES ? RX_IO_BYTES : bytes;
        unsigned transfer = (part+511) & ~511U;
        if (disk_read(block,transfer,lba*512) != transfer) return -1;
        crc = crc_update(crc,block,part);
        bytes -= part;
        lba += transfer/512;
    }
    return ~crc == expected ? 0 : -1;
}

/* The child stack stays in the measured PE and is resumed by rx_coop_step.
 * Validate both GPT headers, the disk identity and both partition arrays
 * before exposing the primary header to the rest of the platform. */
static int disk_probe(struct rx_context *active)
{
    struct rx_boot_record *r = active->record;
#if RX_HAS_IO
    long size = (long)((__typeof__(&linux64_disk_size))RX_XNU_linux64_disk_size)();
#else
    long size = issue(LINUX64_CALL_DISK_SIZE,0,0);
#endif
    if (size < 68*512 || (size & 511)) return 50;
    uint64_t last = ((uint64_t)size>>9)-1;
#if RX_HAS_MEMORY
    unsigned char *h = rx_guest_page(rx_pages.low);
    unsigned char *backup = rx_guest_page(rx_pages.high);
#else
    unsigned char h[512], backup[512];
#endif
    if (disk_read(h,512,512) != 512 || disk_read(backup,512,last*512) != 512) return 51;
    if (!good_header(h,1,last) || !good_header(backup,last,1)) return 52;
    for (unsigned i=40; i<92; ++i)
        if ((i<72 || i>=80) && h[i] != backup[i]) return 53;
    uint32_t count = word(h+80), stride = word(h+84);
    if (!count || (stride != 128 && stride != 256 && stride != 512) ||
        count > (128U<<10)/stride) return 54;
    uint32_t bytes = count*stride, blocks = (bytes+511)/512;
    if (2*blocks+3 >= last || quad(h+72)!=2 || quad(backup+72)!=last-blocks ||
        quad(h+40)<2+blocks || quad(h+48)>=last-blocks || quad(h+40)>quad(h+48))
        return 55;
    if (table_crc(2,bytes,word(h+88)) || table_crc(last-blocks,bytes,word(h+88)))
        return 56;
    /* The lab disk uses 512-byte sectors. Check both unaligned-length
     * XnuDisk probes using the driver interface, not the header copy. */
    unsigned char a[8], b[8];
    if (disk_read(a,8,4096) != 8 || disk_read(b,8,512) != 8 ||
        quad(b) != quad(h) || quad(a) == quad(h)) return 63;
#if RX_HAS_IO
    if (((__typeof__(&linux64_disk_sync))RX_XNU_linux64_disk_sync)()) return 64;
#endif
    r->disk_size = size;
    for (unsigned i=0; i<sizeof(r->sector); ++i) r->sector[i] = h[i];
    return 0;
}

#if RX_HAS_IO
#include "device_test.h"
#if RX_HAS_CHANNEL
#include "att_client.h"
#endif

static int peer_packet(struct rx_frame *packet)
{
    if (packet->length < 14 || packet->length > 1518 || packet->result) return 76;
    if (packet->op == RX_NET_SEND) {
        __typeof__(&linux64_net_send) send = (__typeof__(&linux64_net_send))RX_XNU_linux64_net_send;
        packet->result = send(packet->payload,packet->length);
    } else if (packet->op == RX_NET_RECV) {
        __typeof__(&linux64_net_recv) recv = (__typeof__(&linux64_net_recv))RX_XNU_linux64_net_recv;
        packet->result = recv(packet->payload,packet->length);
    } else {
        return 77;
    }
    return 0;
}
#endif

#if RX_HAS_THREADS
static int thread_nmi(struct rx_boot_record *r)
{
    volatile unsigned long long *ready=&r->nmi_ready, *ack=&r->nmi_ack;
    uintptr_t sp,gs,before;
    __asm__ volatile("movq %%rsp,%0; rdgsbase %1":"=r"(sp),"=r"(before));
    if (sp<RX_THREAD_BASE+1024 || sp>=RX_THREAD_BASE+RX_THREAD_BYTES ||
        *ready || *ack || !r->nmi_cycles || r->nmi_cycles>r->expected_tsc) return 105;
    unsigned long long start=__builtin_ia32_rdtsc();
    *ready=1;
    while (!*ack && __builtin_ia32_rdtsc()-start<r->nmi_cycles)
        __asm__ volatile("pause":::"memory");
    *ready=0;
    __asm__ volatile("rdgsbase %0":"=r"(gs));
    return *ack==1 && gs==before ? 0 : 106;
}
#endif

int rx_io_job(struct rx_context *active)
{
#if RX_HAS_IO
    int (*activate)(unsigned int,unsigned int) = (void *)RX_XNU_rx_fki_io_activate;
    if (activate(LINUX64_ABI_VERSION,1)) return 61;
    int rc;
    if (active->phase == RX_REQUEST_DEVICES) rc = device_probe();
#if RX_HAS_THREADS
    else if (active->phase == RX_REQUEST_THREAD_NMI) rc=thread_nmi(active->record);
#endif
    else if (active->phase == RX_REQUEST_FRAME) rc = peer_packet(&active->wire->frame);
#if RX_HAS_HOSTCALL
    else if (active->phase == RX_REQUEST_DRM) {
        venus_probe(&active->wire->venus);
        rc=0;
    }
    else if (active->phase == RX_REQUEST_SUBMIT) {
        venus_submit(&active->wire->submit);
        rc=0;
    }
#endif
#if RX_HAS_CHANNEL
    else if (active->phase == RX_REQUEST_CHANNEL) {
        /* An invalid peripheral reply must not abort the PE transaction.
         * A completed call permits the owner to close and open a new link. */
        active->wire->att.protocol_error = rx_att_client(&active->wire->att);
        rc = 0;
    }
#endif
    else rc = disk_probe(active);
    if (activate(LINUX64_ABI_VERSION,0)) return 62;
#else
    int rc = disk_probe(active);
#endif
    return rc;
}

#if RX_HAS_THREADS
/* The DEVELOPMENT kernel enters the measured worker at a fixed address.
 * Only this translation unit can supply the active context. */
__attribute__((section(".thread"),used,noinline))
int rx_thread_job(void)
{
    return rx_io_job(&ctx);
}
#endif

int rx_io_step(struct rx_boot_record *r, struct rx_io *io)
{
    if (!r || !io || !r->session) return 57;
    if (r->request != RX_REQUEST_GPT && r->request != RX_REQUEST_CHECK_DISK &&
        !(RX_HAS_THREADS && r->request == RX_REQUEST_THREAD_NMI) &&
        !(RX_HAS_IO && (r->request == RX_REQUEST_DEVICES || r->request == RX_REQUEST_FRAME)) &&
        !(RX_HAS_CHANNEL && r->request == RX_REQUEST_CHANNEL) &&
        !(RX_HAS_HOSTCALL && (r->request == RX_REQUEST_DRM || r->request == RX_REQUEST_SUBMIT))) return 57;
    if (ctx.child) {
        if (io != ctx.wire || r != ctx.record || r->request != ctx.phase ||
            r->session != ctx.session || io->state != RX_IO_REPLY) return 58;
    } else {
        if (io->state != RX_IO_IDLE) return 59;
        ctx.session = r->session;
        ctx.record = r;
        ctx.wire = io;
        ctx.sequence = 0;
        ctx.phase = r->request;
    }
#if RX_HAS_THREADS
    typedef int (*step_t)(unsigned int,struct rx_thread_stats *);
    ctx.parent=1;
    int status=((step_t)RX_XNU_rx_fki_thread_step)(ctx.child!=0,&r->threads);
    ctx.parent=0;
    ctx.child=status==RX_THREAD_WAIT;
    if (ctx.child) status=0;
#else
    int status = rx_coop_step(&ctx);
#endif
    if (ctx.child)
        return io->state == RX_IO_WAIT && !status ? 0 : 60;
    io->state = RX_IO_COMPLETE;
    ctx.record = NULL;
    ctx.wire = NULL;
    return status;
}
