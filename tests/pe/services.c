// SPDX-License-Identifier: APSL-2.0
/* Same XNU driver API, PE transport and assembly yield as the VM. A
 * bounded harness substitutes only for the Linux side of each call. */
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define RX_TEST_IO 1
#include "../../xnu/ryxunx_io.c"
#include "../../xnu/pe/io.c"

int rx_io_native_test(unsigned int op,void *request)
{
    return rx_io_gate(op,request);
}

static struct rx_io wire;
static struct rx_boot_record r;
static int file;
static unsigned long long bytes;
enum mode { VALID, NO_RELEASE, BAD_ARP, EARLY_EOF, SYNC_ERROR, WRITE_BLOCKED };

static int transaction(unsigned op, enum mode mode)
{
    struct linux64_input_event records[] = {
        {3,0,23000},{3,1,10000},{1,30,1},{1,30,0}
    };
    unsigned char request[42];
    unsigned calls=0, sent=0, received=0, read=0, synced=0;
    memset(&wire,0,sizeof(wire));
    memset(&r,0,sizeof(r));
    r.request = op;
    r.session = 109;
    if (mode==NO_RELEASE) records[3].value=1;
    for (;;) {
        int result = rx_io_step(&r,&wire);
        if (result || wire.state == RX_IO_COMPLETE) {
            assert(!rx_io_active);
            if (!result) {
                if (op==RX_REQUEST_GPT) assert(calls==14 && synced==1 && r.disk_size==bytes);
                else assert(read==2 && sent==1 && received==2);
            }
            return result;
        }
        ++calls;
        assert(calls <= RX_IO_MAX_CALLS);
        if (op == RX_REQUEST_GPT) {
            assert(rx_read_request(&wire,r.session,calls,bytes));
            if (wire.op==RX_DISK_SIZE) {
                if (mode==WRITE_BLOCKED) {
                    unsigned char tmp[512]={};
                    /* No host write, even during an active read transaction. */
                    assert(linux64_disk_rw(1,tmp,sizeof(tmp),0)<0);
                }
                wire.result = bytes;
            } else if (wire.op==RX_DISK_SYNC) {
                ++synced;
                wire.result = mode==SYNC_ERROR ? -5 : 0;
            } else {
                wire.result = pread(file,wire.data,wire.length,wire.offset);
            }
        } else {
            assert(rx_device_request(&wire,r.session,calls));
            if (wire.op==RX_INPUT_READ) {
                if (!read++) {
                    memcpy(wire.data,records,sizeof(records));
                    wire.result = mode==EARLY_EOF ? 15 : sizeof(records);
                }
            } else if (wire.op==RX_NET_SEND) {
                assert(!sent++ && wire.length==42);
                memcpy(request,wire.data,sizeof(request));
                wire.result=42;
            } else {
                assert(sent && wire.op==RX_NET_RECV);
                if (received++) {
                    static const unsigned char peer[6]={2,8,8,8,8,9};
                    memcpy(wire.data,request+6,6);
                    memcpy(wire.data+6,peer,6);
                    memcpy(wire.data+12,request+12,9);
                    wire.data[21]=2;
                    memcpy(wire.data+22,peer,6);
                    memcpy(wire.data+28,request+38,4);
                    memcpy(wire.data+32,request+22,10);
                    if (mode==BAD_ARP) wire.data[28]^=1;
                    wire.result=42;
                }
            }
        }
        wire.state=RX_IO_REPLY;
    }
}

static void network(unsigned op, unsigned size, long result)
{
    memset(&wire,0,sizeof(wire));
    memset(&r,0,sizeof(r));
    r.request = RX_REQUEST_FRAME;
    r.session = 813;
    wire.frame.op = op;
    wire.frame.length = size;
    if (size < 14 || size > 1518 || (op!=RX_NET_SEND && op!=RX_NET_RECV)) {
        assert(rx_io_step(&r,&wire)!=0 && wire.state==RX_IO_COMPLETE && !rx_io_active);
        return;
    }
    unsigned char data[1518];
    for (unsigned i=0;i<size;++i) data[i] = (unsigned char)(17*i+3);
    if (op==RX_NET_SEND) memcpy(wire.frame.payload,data,size);
    assert(!rx_io_step(&r,&wire) && rx_device_request(&wire,r.session,1));
    assert(wire.op==op && wire.length==size && wire.frame.result==0);
    if (op==RX_NET_SEND) assert(!memcmp(wire.data,data,size));
    else memcpy(wire.data,data,size);
    wire.result = result;
    wire.state = RX_IO_REPLY;
    assert(!rx_io_step(&r,&wire) && wire.state==RX_IO_COMPLETE && !rx_io_active);
    if (result < 14 || result > (long)size || (op==RX_NET_SEND && result!=size)) {
        assert(wire.frame.result==0);
    } else {
        assert(wire.frame.result==result && !memcmp(wire.frame.payload,data,result));
    }
}

enum drm_fault {
    DRM_OK, DRM_MISSING, DRM_WRONG_VERSION, DRM_NO_CAPSET, DRM_BAD_LENGTH,
    DRM_OVERSIZE, DRM_BAD_ID, DRM_FAILED_CONTEXT, DRM_BAD_CLOSE
};
static void test_venus(enum drm_fault fault)
{
    memset(&wire,0,sizeof(wire));
    memset(&r,0,sizeof(r));
    r.request=RX_REQUEST_DRM;
    r.session=433;
    unsigned calls=0,closed=0;
    for (;;) {
        assert(rx_io_step(&r,&wire)==0);
        if (wire.state==RX_IO_COMPLETE) break;
        assert(rx_rpc_request(&wire,r.session,++calls));
        assert(wire.offset==sizeof(struct rx_venus_message) && calls<=RX_VENUS_CALLS);
        assert(!rx_stream_request(&wire,r.session,calls));
        assert(!rx_device_request(&wire,r.session,calls));
        struct rx_venus_message msg={};
        assert(wire.length<=sizeof(msg));
        memcpy(&msg,rx_rpc_buffer,wire.length);
        struct xnudrm_hdr *h=&msg.header;
        assert(h->magic==XNUDRM_MAGIC && !h->pad && !h->status);
        assert(wire.length==sizeof(*h)+h->payload_len);
        wire.result=wire.length;
        if (calls==1) {
            assert(h->op==XNUDRM_OPEN && !h->client && h->arg0==XNUDRM_VERSION);
            if (fault==DRM_MISSING) wire.result=-19;
            if (fault==DRM_WRONG_VERSION) h->status=-71;
            h->client=75;
        } else if (h->op==XNUDRM_CLOSE) {
            assert(!closed++ && h->client==75);
            if (fault==DRM_BAD_CLOSE) h->status=-9;
        } else {
            assert(h->op==XNUDRM_IOCTL && h->client==75 && !closed);
            if (calls<=8) {
                struct rx_venus_param *p=&msg.payload.query;
                assert(h->arg0==RX_VENUS_PARAM && h->payload_len==sizeof(*p));
                assert(p->param==calls-1 && p->value==16 && p->out==0);
                p->out=calls==8 ? (fault==DRM_NO_CAPSET ? 8 : 16) : 1;
                if (fault==DRM_BAD_LENGTH) --h->payload_len;
                if (fault==DRM_OVERSIZE) wire.result=wire.offset+1;
                if (fault==DRM_BAD_ID) ++h->client;
            } else if (calls==9) {
                struct rx_venus_caps *p=&msg.payload.caps;
                assert(h->arg0==RX_VENUS_CAPS && p->id==4 && !p->version && p->addr==24 &&
                       p->size==sizeof(p->values));
                for (unsigned i=0;i<RX_VENUS_CAP_WORDS;i++) p->values[i]=i+1;
            } else {
                struct rx_venus_context *p=&msg.payload.context;
                assert(calls==10 && h->arg0==RX_VENUS_CONTEXT && p->count==1 &&
                       p->offset==16 && p->param==1 && p->value==4);
                if (fault==DRM_FAILED_CONTEXT) h->status=-95;
            }
        }
        memcpy(rx_rpc_buffer,&msg,wire.length);
        wire.state=RX_IO_REPLY;
    }
    const struct rx_venus_status *v=&wire.venus;
    assert(!rx_io_active && calls==v->calls && v->version==RX_VENUS_VERSION);
    assert(closed==(fault==DRM_MISSING || fault==DRM_WRONG_VERSION ? 0u : 1u));
    assert(rx_venus_valid(v)==(fault==DRM_OK));
    const int expected[]={0,-19,-71,-95,-71,-5,-71,-95,-9};
    assert(v->error==expected[fault]);
}

static void test_submission(void)
{
    struct rx_exec_message msg={
        .h={.magic=RX_EXEC_MAGIC,.op=RX_EXEC_IOCTL,.client=121,.arg0=RX_EXEC_OPERATION},
        .a={.flags=RX_EXEC_RING|RX_EXEC_FENCE,.command=sizeof(struct rx_exec_args),.fence=-1,.ring_idx=1}
    };
    const unsigned lengths[]={4,4096,16384,RX_EXEC_MAX-sizeof(msg.a)};
    msg.h.payload_len=sizeof(msg.a);
    assert(!rx_exec_valid(&msg,sizeof(msg)));
    msg.a.command=0;
    assert(rx_exec_valid(&msg,sizeof(msg)));
    msg.a.flags=RX_EXEC_RING;
    assert(!rx_exec_valid(&msg,sizeof(msg)));
    msg.a.flags|=RX_EXEC_FENCE;
    msg.a.command=sizeof(msg.a);
    for (unsigned int i=0;i<sizeof(lengths)/sizeof(*lengths);++i) {
        msg.a.size=lengths[i];
        msg.h.payload_len=msg.a.size+sizeof(msg.a);
        size_t len=sizeof(msg)+msg.a.size;
        assert(rx_exec_valid(&msg,len));
        assert(!rx_exec_valid(&msg,len-1) && !rx_exec_valid(&msg,len+8));
        /* Reject Linux user pointers or unsupported synchronization metadata. */
        for (int j=0;j<9;j++) {
            struct rx_exec_message broken=msg;
            switch (j) {
            case 0: broken.a.command=UINT64_MAX; break;
            case 1: broken.a.num_in=2; break;
            case 2: broken.a.out_sync=1; break;
            case 3: broken.a.flags|=1; break;
            case 4: broken.a.fence=3; break;
            case 5: broken.a.ring_idx=64; break;
            case 6: broken.h.arg0=RX_VENUS_PARAM; break;
            case 7: broken.h.client=0; break;
            case 8: broken.h.status=-1; break;
            }
            assert(!rx_exec_valid(&broken,len));
        }
        memcpy(rx_rpc_buffer,&msg,sizeof(msg));
        memset(rx_rpc_buffer+sizeof(msg),i+1,msg.a.size);
        memset(&wire,0,sizeof(wire));
        memset(&r,0,sizeof(r));
        r.session=990;
        r.request=RX_REQUEST_SUBMIT;
        wire.submit.bytes=len;
        wire.submit.token=msg.h.client;
        assert(!rx_io_step(&r,&wire) && rx_rpc_request(&wire,r.session,1));
        assert(wire.offset==sizeof(msg.h) && wire.length==len);
        assert(!memcmp(rx_rpc_buffer,&msg,sizeof(msg)) && rx_rpc_buffer[len-1]==i+1);
        struct rx_exec_header ack=msg.h;
        ack.payload_len=0;
        if (i==1) ++ack.client;
        if (i==2) ack.status=-22;
        memcpy(rx_rpc_buffer,&ack,sizeof(ack));
        wire.result=sizeof(ack);
        wire.state=RX_IO_REPLY;
        assert(!rx_io_step(&r,&wire) && wire.state==RX_IO_COMPLETE);
        assert(!rx_io_active && wire.submit.completed==1 && wire.submit.bytes==len &&
               wire.submit.status==(i==1 ? -71 : i==2 ? -22 : 0));
    }
    puts("RX PASS PE execbuffer 4 bytes to 8 MiB payload, invalid fields and foreign ACK");
}

static unsigned int chan_up;
static unsigned channel(unsigned cmd,const unsigned char *input,unsigned length,int disconnect)
{
    memset(&wire,0,sizeof(wire));
    memset(&r,0,sizeof(r));
    r.request=RX_REQUEST_CHANNEL;
    r.session=231;
    wire.att.command=cmd;
    if (cmd==RX_ATT_RECEIVE) wire.att.events=RX_CHAN_EVENT;
    unsigned seq=0;
    for (;;) {
        assert(!rx_io_step(&r,&wire));
        if (wire.state==RX_IO_COMPLETE) break;
        assert(rx_stream_request(&wire,r.session,++seq) && seq<=3);
        assert(!rx_read_request(&wire,r.session,seq,bytes));
        assert(!rx_device_request(&wire,r.session,seq));
        unsigned int op=(unsigned int)wire.offset;
        assert(wire.att.command==cmd);
        switch (op) {
        case RX_CHAN_OPEN:
            assert(!chan_up && cmd==RX_ATT_BEGIN && seq==1);
            chan_up=1;
            break;
        case RX_CHAN_STATE:
            assert(chan_up && cmd==RX_ATT_RECEIVE && seq==1);
            wire.result=disconnect ? LINUX64_CHAN_HUP : LINUX64_CHAN_OPEN;
            wire.att.available=length;
            wire.att.room=disconnect ? 0 : 4096;
            break;
        case RX_CHAN_READ:
            assert(chan_up && cmd==RX_ATT_RECEIVE && seq==2);
            assert(input && length>0 && length==wire.length);
            memcpy(wire.data,input,length);
            wire.result=length;
            length=0;
            break;
        case RX_CHAN_WRITE:
            assert(chan_up && wire.length==9 && wire.data[0]==7 && !wire.data[1]);
            if (cmd==RX_ATT_BEGIN) assert(seq==2 && wire.data[2]==0x10);
            else assert(seq==3 && wire.data[2]==0x08 && wire.data[3]==42 && wire.data[5]==45);
            wire.result=wire.length;
            break;
        case RX_CHAN_CLOSE:
            assert(chan_up && cmd==RX_ATT_CLOSE && seq==1);
            chan_up=0;
            break;
        default: assert(0);
        }
        wire.state=RX_IO_REPLY;
        /* Changing the caller's session cannot resume the parked child. */
        ++r.session;
        assert(rx_io_step(&r,&wire)==58 && wire.state==RX_IO_REPLY);
        --r.session;
    }
    assert(!rx_io_active && !length && seq && wire.sequence==seq);
    return wire.att.protocol_error;
}

static void test_channel(void)
{
    const unsigned char response[]={8,0,0x11,6,42,0,45,0,15,24};
    assert(!channel(RX_ATT_BEGIN,NULL,0,0));
    assert(channel(RX_ATT_RECEIVE,(const unsigned char[]){24,0},2,0)==90);
    assert(!channel(RX_ATT_CLOSE,NULL,0,0) && !rx_fki_chan_dispatch(RX_CHAN_EVENT));
    assert(!channel(RX_ATT_BEGIN,NULL,0,0));
    assert(!channel(RX_ATT_RECEIVE,response,1,0));
    assert(wire.att.report.phase==1 && wire.att.report.notifications==1);
    assert(!channel(RX_ATT_RECEIVE,response+1,sizeof(response)-1,0));
    assert(wire.att.report.phase==2 && wire.att.report.notifications==2);
    assert(channel(RX_ATT_RECEIVE,NULL,0,1)==87 && wire.att.report.disconnected);
    assert(!channel(RX_ATT_CLOSE,NULL,0,0));
    assert(!chan_up && !rx_chan_handler && !rx_chan_context);
    puts("RX PASS PE stream yield, session mismatch, partial discovery and recovery");
}

int main(int argc,char **argv)
{
    assert(argc==2);
    file = open(argv[1],O_RDONLY|O_NOFOLLOW);
    struct stat st;
    assert(file>=0 && !fstat(file,&st) && S_ISREG(st.st_mode));
    bytes=st.st_size;
    assert(!transaction(RX_REQUEST_GPT,VALID));
    assert(transaction(RX_REQUEST_GPT,SYNC_ERROR)==64);
    assert(!transaction(RX_REQUEST_GPT,WRITE_BLOCKED));
    assert(!transaction(RX_REQUEST_DEVICES,VALID));
    assert(transaction(RX_REQUEST_DEVICES,NO_RELEASE)==71);
    assert(transaction(RX_REQUEST_DEVICES,EARLY_EOF)==70);
    assert(transaction(RX_REQUEST_DEVICES,BAD_ARP)==75);
    assert(!transaction(RX_REQUEST_DEVICES,VALID));
    network(RX_NET_SEND,1514,1514);
    network(RX_NET_SEND,1514,1513);
    network(RX_NET_RECV,1518,1514);
    network(RX_NET_RECV,1518,1519);
    network(RX_NET_RECV,1518,-5);
    network(RX_NET_RECV,1518,0);
    network(RX_NET_SEND,13,13);
    network(RX_NET_RECV,1519,0);
    network(RX_DISK_SIZE,512,0);
    network(RX_NET_SEND,14,14);
    test_channel();
    for (int fault=DRM_OK;fault<=DRM_BAD_CLOSE;fault++) test_venus(fault);
    test_venus(DRM_OK);
    puts("RX PASS PE Venus protocol and service errors, context release and reopen");
    test_submission();
    assert(!transaction(RX_REQUEST_DEVICES,VALID));
    puts("RX PASS Darwin network transmit, receive, MTU, short, empty and invalid frames");
    assert(!close(file));
    puts("RX PASS native device ABI: ARP, input frames, sync, negative replies, repeated attach");
    return 0;
}
