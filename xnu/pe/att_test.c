// SPDX-License-Identifier: APSL-2.0
/* Native byte-stream fixture for the measured ATT client. The VM integration
 * test uses the real FKI device, two independent VHCI controllers and L2CAP. */
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
#define RX_TEST_IO 1
#define RX_TEST_ATT 1
#include "../ryxunx_io.c"
#include "att_client.h"

static unsigned char sent[25], packet[25];
static unsigned received, transmitted, opened, hung;
static struct rx_att call;

int rx_io_native_test(unsigned int op, void *request)
{
    struct linux64_chan_req *q=request;
    assert(op==LINUX64_CALL_CHAN && q->chan==1);
    assert(q->op==RX_CHAN_OPEN || opened);
    q->result=0;
    switch (q->op) {
    case RX_CHAN_OPEN: assert(!opened); opened=1; break;
    case RX_CHAN_CLOSE: opened=0; break;
    case RX_CHAN_READ:
        assert(q->len==received && received<=sizeof(packet));
        memcpy(q->buf,packet,received);
        q->result=received;
        received=0;
        break;
    case RX_CHAN_WRITE:
        assert(!hung && q->len<=sizeof(sent) && q->len>=3);
        memcpy(sent,q->buf,q->len);
        assert(rx_le16(sent)==q->len-2);
        q->result=q->len;
        ++transmitted;
        break;
    case RX_CHAN_STATE:
        q->in=received;
        q->out=hung ? 0 : 4096;
        q->result=hung ? LINUX64_CHAN_HUP : LINUX64_CHAN_OPEN;
        break;
    default: assert(0);
    }
    return 0;
}

static void begin(void)
{
    call=(struct rx_att){.command=RX_ATT_BEGIN};
    hung=received=transmitted=0;
    assert(!rx_att_client(&call) && opened && call.report.phase==1);
    assert(transmitted==1 && sent[2]==0x10 && rx_le16(sent+3)==1 &&
           rx_le16(sent+5)==0xffff && rx_le16(sent+7)==0x2800);
    call.command=RX_ATT_RECEIVE;
    assert(rx_att_client(&call)!=0 && !call.report.notifications);
    call.events=RX_CHAN_EVENT;
}

static int deliver(const uint8_t *bytes, unsigned length)
{
    assert(length<=sizeof(packet));
    if (length) memcpy(packet,bytes,length);
    received=length;
    return rx_att_client(&call);
}
static void end(void)
{
    call.command=RX_ATT_CLOSE;
    assert(!rx_att_client(&call));
    assert(!opened && !rx_fki_chan_dispatch(RX_CHAN_EVENT));
}
static const uint8_t service[]={8,0,0x11,6,18,1,25,1,0x0f,0x18};
static const uint8_t characteristic[]={9,0,0x09,7,19,1,2,20,1,0x19,0x2a};

static void discover(void)
{
    begin();
    for (unsigned i=0;i<sizeof(service);++i) {
        assert(!deliver(service+i,1));
        if (i<sizeof(service)-1) assert(transmitted==1);
    }
    assert(call.report.phase==2 && sent[2]==8 && rx_le16(sent+3)==274 && rx_le16(sent+5)==281);
    assert(!deliver(characteristic,sizeof(characteristic)));
    assert(call.report.phase==3 && sent[2]==10 && rx_le16(sent+3)==276);
}

int main(void)
{
    struct rx_io io={.version=RX_IO_VERSION,.state=RX_IO_WAIT,.session=17,.sequence=2,
                     .op=RX_CHAN_CALL,.offset=(1ULL<<32)|RX_CHAN_STATE};
    assert(rx_stream_request(&io,17,2));
    assert(!rx_stream_request(&io,16,2) && !rx_stream_request(&io,17,1));
    io.att.room=2;
    assert(!rx_stream_request(&io,17,2));
    io.att.room=0;
    io.offset=RX_CHAN_STATE;
    assert(!rx_stream_request(&io,17,2));
    io.offset=(1ULL<<32)|RX_CHAN_WRITE;
    assert(!rx_stream_request(&io,17,2));
    io.length=RX_IO_BYTES;
    assert(rx_stream_request(&io,17,2));
    ++io.length;
    assert(!rx_stream_request(&io,17,2));
    assert(!rx_fki_io_activate(LINUX64_ABI_VERSION,1));
    for (int i=0;i<2;++i) {
        discover();
        for (int j=0;j<3;++j) {
            uint8_t value[]={2,0,0x0b,(uint8_t)(j*50)};
            assert(!deliver(value,sizeof(value)));
            assert(call.report.percent==value[3] && call.report.replies==(unsigned)j+1);
        }
        assert(transmitted==5 && call.report.phase==4);
        hung=1;
        assert(!deliver(NULL,0) && call.report.disconnected);
        end();
    }
    uint8_t bad[sizeof(service)];
    for (unsigned i=0;i<sizeof(bad);++i) {
        begin();
        memcpy(bad, service,sizeof(bad));
        bad[i]^=0xff;
        int rc=deliver(bad,sizeof(bad));
        /* A larger inclusive group end is still valid. Check that this
         * dynamically discovered handle is used in the next request. */
        if (i==6 || i==7) {
            assert(!rc && call.report.phase==2 && rx_le16(sent+5)==rx_le16(bad+6));
        } else {
            assert(rc==(i<2 ? 90 : 83) && transmitted==1);
        }
        end();
    }
    begin();
    assert(deliver((const uint8_t[]){24,0},2)==90);
    end();
    begin();
    assert(deliver((const uint8_t[]){8,0,0x11,6,18,1,25,1,1,0},10)==83);
    end();
    begin();
    assert(!deliver(service,sizeof(service)));
    assert(deliver((const uint8_t[]){9,0,9,7,19,1,0,20,1,0x19,0x2a},11)==84);
    end();
    discover();
    assert(deliver((const uint8_t[]){2,0,0x0b,101},4)==85);
    end();
    discover();
    hung=1;
    assert(deliver(NULL,0)==87);
    end();
    puts("RX PASS ATT stream framing, dynamic handles, partial replies, malformed data and reopen");
    return 0;
}
