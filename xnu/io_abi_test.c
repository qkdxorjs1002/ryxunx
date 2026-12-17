// SPDX-License-Identifier: APSL-2.0
/* Check the native driver's ABI with host errors and partial responses.
 * The VM integration test uses a real NVMe namespace and FKI instead. */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#define RX_TEST_IO 1
#include "ryxunx_io.c"

static int fault;
static unsigned char bytes[12288];
static unsigned reads;
static unsigned notifications;

static void event(void *p)
{
    assert(p == &notifications);
    ++notifications;
}

int rx_io_native_test(unsigned int op, void *request)
{
    if (fault == 1) return -1;
    switch (op) {
    case LINUX64_CALL_HOSTCALL: {
        struct linux64_hostcall_req *q=request;
        assert(q->len && q->max && q->len <= RX_HOSTCALL_LIMIT && q->max <= RX_HOSTCALL_LIMIT);
        q->result=fault==2 ? (long)q->max+1 : fault==3 ? -4096 : fault==4 ? -19 : 1;
        if (fault==5) ++q->max;
        if (fault==6) q->req=q->reply;
        if (!fault) *(unsigned char *)q->reply=*(const unsigned char *)q->req;
        return 0;
    }
    case LINUX64_CALL_CHAN: {
        struct linux64_chan_req *q = request;
        assert(q->chan == 1 && q->len <= RX_IO_LIMIT);
        q->result = 0;
        if (q->op == LINUX64_CHAN_OP_STATE) {
            q->in = 13;
            q->out = fault == 4 ? 0 : 512;
            q->result = fault == 4 || fault == 5 ? LINUX64_CHAN_HUP : LINUX64_CHAN_OPEN;
        } else if (q->op == LINUX64_CHAN_OP_READ || q->op == LINUX64_CHAN_OP_WRITE) {
            q->result = fault == 4 ? -32 : (long)q->len + (fault == 2) - (fault == 3);
        }
        return 0;
    }
    case LINUX64_CALL_DISK_SIZE:
        *(uint64_t *)request = sizeof(bytes);
        return 0;
    case LINUX64_CALL_DISK_RW: {
        struct linux64_rw_req *rw = request;
        if (rw->write) {
            rw->result = -30;
            return 0;
        }
        assert(rw->len <= RX_IO_LIMIT && rw->off <= sizeof(bytes)-rw->len);
        ++reads;
        for (unsigned i=0; i<rw->len; ++i)
            ((unsigned char *)rw->buf)[i] = bytes[rw->off+i];
        rw->result = (long)rw->len + (fault == 2) - (fault == 3);
        return 0;
    }
    case LINUX64_CALL_DISK_SYNC:
        *(int64_t *)request = -5;
        return 0;
    case LINUX64_CALL_NET_SEND:
    case LINUX64_CALL_NET_RECV:
    case LINUX64_CALL_INPUT_READ: {
        struct linux64_buf_req *buf = request;
        buf->result = (long)buf->len + (fault == 2) - (fault == 3);
        return 0;
    }
    default:
        return -1;
    }
}

int main(void)
{
    unsigned char buffer[10000] = {};
    for (unsigned i=0; i<sizeof(bytes); ++i) bytes[i]=(i*37+5)&255;
    assert(!linux64_disk_size());
    assert(linux64_disk_rw(0, buffer, 8, 512)<0 && !reads);
    assert(linux64_disk_sync()<0 && linux64_input_read(buffer,16)==-19);
    assert(linux64_net_send(buffer, 1514)==0);
    assert(rx_fki_io_activate(LINUX64_ABI_VERSION-1,1)<0);
    assert(!rx_fki_io_activate(LINUX64_ABI_VERSION,1));
    assert(rx_fki_io_activate(LINUX64_ABI_VERSION,1)<0);
    assert(linux64_disk_size()==sizeof(bytes));
    assert(linux64_disk_rw(0,buffer,8,4096)==8 && buffer[7]==bytes[4103]);
    assert(linux64_disk_rw(0,buffer,sizeof(buffer),17)==sizeof(buffer) && reads==4);
    for (unsigned i=0;i<sizeof(buffer);++i) assert(buffer[i]==bytes[i+17]);
    assert(linux64_disk_rw(1,buffer,512,0)==-30);
    assert(linux64_disk_rw(0,buffer,512,~0UL-1)<0);
    assert(linux64_disk_rw(0,buffer,0,512)<0);
    assert(linux64_disk_sync()==-5);
    assert(linux64_net_send(buffer,13)==0 && linux64_net_send(buffer,1519)==0);
    assert(linux64_net_send(buffer,1514)==1514 && linux64_net_recv(buffer,60)==60);
    assert(linux64_input_read(buffer,19)==16);
    unsigned long in=0, out=0;
    assert(linux64_chan_open(0,event,&notifications)==-16);
    assert(linux64_chan_open(1,NULL,&notifications)==-22);
    assert(linux64_chan_open(2,event,&notifications)==-22);
    assert(!linux64_chan_open(1,event,&notifications));
    assert(linux64_chan_open(1,event,&notifications)==-16);
    assert(!rx_fki_chan_dispatch(LINUX64_EVENT_CHAN(0)) && !notifications);
    assert(rx_fki_chan_dispatch(LINUX64_EVENT_CHAN(1))==2 && notifications==1);
    assert(linux64_chan_state(1,&in,&out)==LINUX64_CHAN_OPEN && in==13 && out==512);
    assert(linux64_chan_write(1,buffer,sizeof(buffer))==RX_IO_LIMIT);
    assert(linux64_chan_write(0,buffer,3)<0 && linux64_chan_read(1,NULL,2)<0);
    assert(!rx_fki_io_activate(LINUX64_ABI_VERSION,0));
    assert(!rx_fki_chan_dispatch(2) && linux64_chan_read(1,buffer,2)<0);
    assert(!rx_fki_io_activate(LINUX64_ABI_VERSION,1));
    fault=1;
    assert(linux64_chan_write(1,buffer,3)==-5);
    assert(!linux64_disk_size() && linux64_disk_rw(0,buffer,8,512)<0);
    fault=2;
    assert(linux64_chan_read(1,buffer,3)==-5);
    assert(linux64_disk_rw(0,buffer,512,0)<0 && linux64_input_read(buffer,16)<0);
    assert(!linux64_net_recv(buffer,64));
    fault=3;
    assert(linux64_chan_read(1,buffer,3)==2);
    assert(linux64_disk_rw(0,buffer,512,0)==511 && linux64_input_read(buffer,16)<0);
    assert(!linux64_net_send(buffer,1514));
    fault=4;
    assert(linux64_chan_state(1,&in,&out)==LINUX64_CHAN_HUP && in==13 && out==0);
    assert(linux64_chan_write(1,buffer,3)==-32);
    fault=5;
    assert(!linux64_chan_state(1,&in,&out) && !in && !out);
    linux64_chan_close(1);
    assert(!rx_fki_chan_dispatch(2) && notifications==1);
    assert(linux64_chan_read(1,buffer,3)<0);
    fault=0;
    assert(!linux64_chan_open(1,event,&notifications));
    linux64_chan_close(1);
    puts("RX PASS Darwin XnuChan channel isolation, events, partial I/O, hangup and reopen");
    static unsigned char message[RX_HOSTCALL_LIMIT];
    message[0]=0xcd;
    assert(linux64_hostcall(message,sizeof(message),buffer,sizeof(buffer))==1 && buffer[0]==0xcd);
    assert(linux64_hostcall(NULL,2,buffer,2)==-22 && linux64_hostcall(buffer,1,NULL,2)==-22);
    assert(linux64_hostcall(buffer,0,bytes,1)==-22 && linux64_hostcall(buffer,1,bytes,0)==-22);
    assert(linux64_hostcall((const void *)(uintptr_t)-3,4,bytes,1)==-22);
    assert(linux64_hostcall(message,sizeof(message)+1,bytes,1)==-90);
    assert(linux64_hostcall(bytes,1,message,sizeof(message)+1)==-90);
    for (fault=1;fault<=6;fault++)
        assert(linux64_hostcall(bytes,1,buffer,2)==(fault==4 ? -19 : -5));
    fault=0;
    assert(!rx_fki_io_activate(LINUX64_ABI_VERSION,0));
    assert(linux64_hostcall(message,sizeof(message),buffer,2)==-6);
    puts("RX PASS Darwin hostcall bounds, malformed replies and disconnected service");
    assert(!linux64_disk_size() && !linux64_net_recv(buffer,60));
    puts("RX PASS native LINUX64 ABI storage, HID and Ethernet bounds and host errors");
    return 0;
}
