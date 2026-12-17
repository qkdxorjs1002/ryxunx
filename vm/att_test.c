/* SPDX-License-Identifier: GPL-2.0-only */
#include "att_battery.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct rx_att_peer p={0};
    uint8_t out[23], service[]={16,1,0,255,255,0,40};
    uint8_t chr[]={8,1,0,4,0,3,40}, read[]={10,3,0}, subscribe[]={18,4,0,1,0};
    uint8_t info[]={4,4,0,4,0};
    assert(rx_att_reply(&p,75,service,7,out)==8 && rx_u16(out+6)==0x180f);
    assert(rx_att_reply(&p,75,chr,7,out)==9 && rx_u16(out+7)==0x2a19);
    assert(rx_att_reply(&p,75,info,5,out)==6 && rx_u16(out+4)==0x2902);
    assert(rx_att_reply(&p,75,read,3,out)==2 && out[0]==11 && out[1]==75);
    assert(!rx_att_update(&p,76,out));
    assert(rx_att_reply(&p,75,subscribe,5,out)==1 && out[0]==19);
    assert(!rx_att_update(&p,75,out));
    assert(rx_att_update(&p,76,out)==4 && out[0]==27 && out[3]==76);
    assert(!rx_att_update(&p,76,out));
    subscribe[3]=2;
    assert(rx_att_reply(&p,75,subscribe,5,out)==5 && out[0]==1 && out[4]==19 && p.subscribed);
    subscribe[3]=0;
    assert(rx_att_reply(&p,75,subscribe,5,out)==1 && !rx_att_update(&p,76,out));
    assert(rx_att_reply(&p,75,read,2,out)==5 && out[4]==4);
    assert(!rx_att_reply(&p,101,read,3,out));
    assert(!rx_att_reply(&p,75,NULL,0,out));
    puts("RX PASS isolated ATT battery service discovery, read and change subscription");
}
