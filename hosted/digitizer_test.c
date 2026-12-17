/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include "direct_touch.h"

static int decode(struct rx_touch_decoder *d, const uint8_t *packet)
{
    for (int i=0; i<RX_PARTS; ++i) {
        int rc=rx_decode_touch(d,packet+RX_SLOT*i);
        if (rc || i==RX_PARTS-1) return rc;
    }
    return -1;
}

static void event(struct rx_mt *d, int out, unsigned type, unsigned code, int value)
{
    struct input_event e={.type=type,.code=code,.value=value};
    assert(!rx_mt_event(d,-1,&e,out));
}

int main(void)
{
    struct rx_touch_decoder desktop={0};
    struct rx_touch_frame mid, now;
    uint8_t *count=&desktop.state.bytes[RX_REPORT_SIZE-1];
    assert(!rx_touch_phases(&desktop,&mid,&now));
    *count=1;
    rx_set_finger(&desktop.state,0,1,50,16,0);
    assert(rx_touch_phases(&desktop,&mid,&now));
    assert(mid.bytes[0]==2 && now.bytes[0]==7 && desktop.state.bytes[0]==3);
    assert(mid.bytes[2]==50 && mid.bytes[4]==16 && mid.bytes[RX_REPORT_SIZE-1]==1);
    rx_set_finger(&desktop.state,0,1,60,17,0);
    assert(!rx_touch_phases(&desktop,&mid,&now) && now.bytes[0]==7 && now.bytes[2]==60);
    *count=0;
    rx_set_finger(&desktop.state,0,0,0,0,0);
    assert(rx_touch_phases(&desktop,&mid,&now));
    assert(mid.bytes[0]==2 && mid.bytes[2]==60 && mid.bytes[4]==17 && !now.bytes[0]);
    assert(!rx_touch_phases(&desktop,&mid,&now));
    *count=2;
    rx_set_finger(&desktop.state,1,1,600,140,0);
    rx_set_finger(&desktop.state,9,1,222,164,0);
    assert(rx_touch_phases(&desktop,&mid,&now));
    assert(mid.bytes[6]==2 && mid.bytes[54]==2 && mid.bytes[RX_REPORT_SIZE-1]==2);
    assert(now.bytes[6]==3 && now.bytes[54]==3);
    *count=1;
    rx_set_finger(&desktop.state,1,0,0,0,0);
    assert(rx_touch_phases(&desktop,&mid,&now));
    assert(mid.bytes[6]==2 && !now.bytes[6] && now.bytes[54]==3);
    *count=0;
    rx_set_finger(&desktop.state,9,0,0,0,0);
    assert(rx_touch_phases(&desktop,&mid,&now) && !desktop.multiple);
    assert(mid.bytes[54]==2 && mid.bytes[56]==222 && !now.bytes[54]);
    struct rx_mt device={.count=10,.lo_x=-5,.hi_x=40,.lo_y=0,.hi_y=2048,.right_up=1};
    struct rx_touch_decoder d={0};
    uint8_t pkt[RX_SLOT*RX_PARTS];
    int p[2];
    assert(pipe(p)==0);
    assert(rx_mt_probe(&device,-1,0)<0);
    assert(rx_touch_axis(0,INT_MIN,INT_MAX)==16384);
    assert(rx_touch_axis(5,10,10)==0);
    assert(rx_touch_axis(INT_MAX,-8,12)==32767);
    rx_mt_clear(&device);
    device.seq=255;
    event(&device,p[1],EV_ABS,ABS_MT_TRACKING_ID,71);
    event(&device,p[1],EV_ABS,ABS_MT_POSITION_X,-5);
    event(&device,p[1],EV_ABS,ABS_MT_POSITION_Y,2048);
    event(&device,p[1],EV_ABS,ABS_MT_SLOT,9);
    event(&device,p[1],EV_ABS,ABS_MT_TRACKING_ID,42);
    event(&device,p[1],EV_ABS,ABS_MT_POSITION_X,40);
    event(&device,p[1],EV_ABS,ABS_MT_POSITION_Y,0);
    event(&device,p[1],EV_ABS,ABS_MT_SLOT,10);
    event(&device,p[1],EV_ABS,ABS_MT_TRACKING_ID,900);
    event(&device,p[1],EV_SYN,SYN_REPORT,0);
    assert(read(p[0],pkt,sizeof(pkt))==sizeof(pkt));
    assert(!device.seq && decode(&d,pkt)==1 && d.state.bytes[RX_REPORT_SIZE-1]==2);
    assert(d.state.bytes[0]==3 && d.state.bytes[2]==255 && d.state.bytes[3]==127);
    assert(d.state.bytes[4]==255 && d.state.bytes[5]==127 && d.state.bytes[54]==3);
    assert(!d.state.bytes[56] && !d.state.bytes[57] && !d.state.bytes[58] && !d.state.bytes[59]);
    for (int i=0; i<RX_PARTS-1; ++i) {
        struct rx_touch_decoder partial={0};
        for (int j=0; j<RX_PARTS; ++j)
            if (i!=j) assert(rx_decode_touch(&partial,pkt+RX_SLOT*j)<=0);
        assert(decode(&partial,pkt)==1);
    }
    pkt[RX_SLOT+2]^=1;
    assert(decode(&d,pkt)<0);
    pkt[RX_SLOT+2]^=1;
    for (int i=0; i<(int)sizeof(pkt); ++i) {
        uint8_t save=pkt[i];
        pkt[i]=0xff;
        int off=i%RX_SLOT;
        if (off==0 || off==1 || off==3 || off==4 || off==5 || off==7 ||
            off==9 || off==10 || off==11 || off==13 || off==15)
            assert(decode(&d,pkt)<0);
        pkt[i]=save;
    }
    assert(fcntl(p[1],F_SETFL,O_NONBLOCK)==0);
    while (write(p[1],pkt,sizeof(pkt))==sizeof(pkt)) {}
    assert(errno==EAGAIN);
    event(&device,p[1],EV_ABS,ABS_MT_SLOT,0);
    event(&device,p[1],EV_ABS,ABS_MT_TRACKING_ID,-1);
    event(&device,p[1],EV_SYN,SYN_REPORT,0);
    assert(device.pending);
    event(&device,p[1],EV_ABS,ABS_MT_SLOT,9);
    event(&device,p[1],EV_ABS,ABS_MT_TRACKING_ID,-1);
    assert(fcntl(p[0],F_SETFL,O_NONBLOCK)==0);
    while (read(p[0],pkt,sizeof(pkt))>0) {}
    assert(!rx_mt_flush(&device,p[1]));
    assert(read(p[0],pkt,sizeof(pkt))==sizeof(pkt));
    assert(decode(&d,pkt)==1 && d.state.bytes[RX_REPORT_SIZE-1]==1);
    event(&device,p[1],EV_SYN,SYN_REPORT,0);
    assert(read(p[0],pkt,sizeof(pkt))==sizeof(pkt));
    assert(decode(&d,pkt)==1 && d.state.bytes[RX_REPORT_SIZE-1]==0);
    event(&device,p[1],EV_SYN,SYN_DROPPED,0);
    event(&device,p[1],EV_ABS,ABS_MT_TRACKING_ID,22);
    assert(device.id[9]==-1);
    struct input_event sync={.type=EV_SYN,.code=SYN_REPORT};
    assert(rx_mt_event(&device,-1,&sync,p[1])<0);
    assert(read(p[0],pkt,sizeof(pkt))==sizeof(pkt));
    assert(decode(&d,pkt)==1 && d.state.bytes[RX_REPORT_SIZE-1]==0);
    close(p[1]);
    close(p[0]);
    puts("RX PASS touch slots, rotation, packet loss, flow control and lift");
}
