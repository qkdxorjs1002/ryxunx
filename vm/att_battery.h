/* SPDX-License-Identifier: GPL-2.0-only */
/* Minimal, test-only primary Battery Service at handles 1..4. The peer
 * serves the Q35 ACPI battery through a real LE connection and ATT CID. */
#ifndef RX_ATT_BATTERY_H
#define RX_ATT_BATTERY_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

struct rx_att_peer { uint8_t subscribed, last; };

static inline unsigned rx_u16(const uint8_t *b)
{
    return b[0] | (unsigned)b[1]<<8;
}

static inline size_t rx_att_reply(struct rx_att_peer *p, unsigned level,
                                 const uint8_t *q, size_t n, uint8_t out[23])
{
    if (!n || level>100 || (q[0]&0x40)) return 0;
    unsigned start=n>=3 ? rx_u16(q+1) : 0;
    unsigned end=n>=5 ? rx_u16(q+3) : 0;
    unsigned err=4; /* invalid PDU */
    uint8_t service[]={0x11,6,1,0,4,0,0x0f,0x18};
    uint8_t characteristic[]={0x09,7,2,0,0x12,3,0,0x19,0x2a};
    switch (q[0]) {
    case 0x02:
        if (n!=3 || start<23) break;
        out[0]=3;out[1]=23;out[2]=0;return 3;
    case 0x10: /* Read By Group Type */
    case 0x08: /* Read By Type */
        if (n!=7) break;
        if (!start || end<start) { err=1;break; }
        if (q[0]==0x10 && start==1 && rx_u16(q+5)==0x2800) {
            memcpy(out,service,sizeof(service));return sizeof(service);
        }
        if (q[0]==0x08 && start<=2 && end>=2 && rx_u16(q+5)==0x2803) {
            memcpy(out,characteristic,sizeof(characteristic));return sizeof(characteristic);
        }
        err=0x0a;break;
    case 0x04: { /* Find Information, 16-bit UUIDs */
        static const uint16_t ids[]={0x2800,0x2803,0x2a19,0x2902};
        if (n!=5) break;
        if (!start || end<start) { err=1;break; }
        if (start>4) { err=0x0a;break; }
        size_t length=2;
        out[0]=5;out[1]=1;
        for (unsigned h=start;h<=end && h<=4;h++) {
            out[length++]=(uint8_t)h;
            out[length++]=0;
            out[length++]=(uint8_t)ids[h-1];
            out[length++]=ids[h-1]>>8;
        }
        return length;
    }
    case 0x0a: /* Read */
        if (n!=3) break;
        out[0]=0x0b;
        if (start==1) { memcpy(out+1,service+6,2); return 3; }
        if (start==2) { memcpy(out+1,characteristic+4,5); return 6; }
        if (start==3) { out[1]=(uint8_t)level;return 2; }
        if (start==4) { out[1]=p->subscribed;out[2]=0;return 3; }
        err=1;break;
    case 0x12: /* Write client characteristic configuration */
        if (n!=5) break;
        if (start!=4) { err=(!start || start>4)?1:3;break; }
        if (end>1) { err=0x13;break; }
        p->subscribed=(uint8_t)end;
        p->last=(uint8_t)level;
        out[0]=0x13;return 1;
    default:
        err=6;break;
    }
    out[0]=1;out[1]=q[0];out[2]=(uint8_t)start;out[3]=start>>8;out[4]=(uint8_t)err;
    return 5;
}

static inline size_t rx_att_update(struct rx_att_peer *p,unsigned level,uint8_t out[23])
{
    if (!p->subscribed || level>100 || level==p->last) return 0;
    p->last=(uint8_t)level;
    out[0]=0x1b;out[1]=3;out[2]=0;out[3]=(uint8_t)level;
    return 4;
}
#endif
