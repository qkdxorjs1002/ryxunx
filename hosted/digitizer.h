/* SPDX-License-Identifier: GPL-2.0-only OR APSL-2.0 */
#ifndef RYXUNX_DIGITIZER_H
#define RYXUNX_DIGITIZER_H
#include <stdint.h>

/* A frame is an array of five consecutive type-5 records in XnuHID's
 * 16-byte ring. Each holds a frame sequence, part index, and two fingers.
 * All coordinates are unsigned little-endian HID logical values, 0..32767.
 * Every frame is complete, including unoccupied slots. Losing any part
 * cannot turn a release into a press or pair fields from different frames. */
enum {
    RX_TOUCH_TYPE=5, RX_FINGERS=10, RX_PARTS=RX_FINGERS/2, RX_SLOT=16,
    RX_POINT_SIZE=6, RX_REPORT_SIZE=RX_FINGERS*RX_POINT_SIZE+1,
    RX_MAX_AXIS=32767
};

struct rx_touch_frame {
    uint8_t bytes[RX_REPORT_SIZE];
};

struct rx_touch_decoder {
    struct rx_touch_frame state;
    uint8_t seq, next;
    uint8_t multiple;
    struct rx_touch_frame last;
};

static inline uint16_t rx_touch_axis(int v, int min, int max)
{
    if (max<=min || v<=min) return 0;
    if (v>=max) return RX_MAX_AXIS;
    int64_t range=(int64_t)max-min;
    return (uint16_t)((((int64_t)v-min)*RX_MAX_AXIS+range/2)/range);
}

static inline void rx_set_finger(struct rx_touch_frame *out, unsigned slot,
                                 int down, unsigned x, unsigned y, int right_up)
{
    if (slot>=RX_FINGERS || x>RX_MAX_AXIS || y>RX_MAX_AXIS) return;
    if (right_up) {
        unsigned u=x;
        x=y;
        y=RX_MAX_AXIS-u;
    }
    uint8_t *f=&out->bytes[slot*RX_POINT_SIZE];
    f[0]=down?3:0; /* Tip Switch, In Range */
    f[1]=(uint8_t)slot;
    f[2]=(uint8_t)x; f[3]=(uint8_t)(x>>8);
    f[4]=(uint8_t)y; f[5]=(uint8_t)(y>>8);
}

static inline void rx_encode_touch(const struct rx_touch_frame *in, uint8_t seq,
                                   uint8_t *slots)
{
    for (unsigned i=0; i<RX_PARTS; ++i) {
        uint8_t *r=slots+i*RX_SLOT;
        r[0]=RX_TOUCH_TYPE;
        r[1]=RX_SLOT-2;
        r[2]=seq;
        r[3]=(uint8_t)i;
        for (unsigned j=0; j<2*RX_POINT_SIZE; ++j)
            r[4+j]=in->bytes[2*RX_POINT_SIZE*i+j];
    }
}

/* Complete report returns 1, partial 0, invalid -1. Caller publishes only
 * after 1. A fresh part zero is a resynchronization point. */
static inline int rx_decode_touch(struct rx_touch_decoder *in, const uint8_t *r)
{
    unsigned index=r[3];
    if (index==0) {
        in->seq=r[2];
        in->next=0;
    }
    if (r[0]!=RX_TOUCH_TYPE || r[1]!=RX_SLOT-2 || index>=RX_PARTS ||
        r[2]!=in->seq || in->next!=index) {
        in->next=0;
        return -1;
    }
    for (unsigned i=0; i<2; ++i) {
        const uint8_t *p=r+4+i*RX_POINT_SIZE;
        if ((p[0]!=3 && p[0]!=0) || p[1]!=index*2+i || (p[3]|p[5])&128) {
            in->next=0;
            return -1;
        }
        for (unsigned j=0; j<RX_POINT_SIZE; ++j)
            in->state.bytes[(index*2+i)*RX_POINT_SIZE+j]=p[j];
    }
    if (++in->next!=RX_PARTS) return 0;
    in->next=0;
    unsigned count=0;
    for (unsigned i=0; i<RX_FINGERS; ++i) count+=!!in->state.bytes[RX_POINT_SIZE*i];
    in->state.bytes[RX_REPORT_SIZE-1]=(uint8_t)count;
    return 1;
}

/* The pointer leaves proximity only after the button has been released.
 * IOHID dispatches absolute pointer state while the transducer is in range.
 * Announce the location before first contact and retain the final point at
 * lift. Mixing in a second mouse stream would lose ordering across devices.
 * Continue to deliver concurrent fingers as separate contacts. */
static inline int rx_touch_phases(struct rx_touch_decoder *in,
                                  struct rx_touch_frame *transition,
                                  struct rx_touch_frame *current)
{
    unsigned count=in->state.bytes[RX_REPORT_SIZE-1];
    unsigned nearby=0;
    int changed=0;
    if (!count) in->multiple=0;
    if (count>1) in->multiple=1;
    *current=in->state;
    for (unsigned i=0; i<RX_FINGERS; ++i) {
        uint8_t *next=&current->bytes[RX_POINT_SIZE*i];
        const uint8_t *old=&in->last.bytes[RX_POINT_SIZE*i];
        uint8_t *mid=&transition->bytes[RX_POINT_SIZE*i];
        if (next[0] && !in->multiple) next[0]|=4; /* HID Button 1 */
        int boundary=(!next[0] != !old[0]);
        const uint8_t *pos=(!next[0] && old[0]) ? old : next;
        for (unsigned j=1; j<RX_POINT_SIZE; ++j) mid[j]=pos[j];
        mid[0]=boundary ? 2 : next[0];
        if (mid[0]) ++nearby;
        changed|=boundary;
    }
    transition->bytes[RX_REPORT_SIZE-1]=(uint8_t)nearby;
    in->last=*current;
    return changed;
}

#ifdef __cplusplus
/* Touch Screen / Finger. Each logical collection contributes a 6-byte
 * contact. Contact Count terminates the fixed-width parallel report. */
#define RX_HID_FINGER \
    0x05,0x0d,0x09,0x22,0xa1,0x02, \
    0x09,0x42,0x09,0x32,0x15,0,0x25,1,0x75,1,0x95,2,0x81,2, \
    0x05,0x09,0x09,0x01,0x95,1,0x81,2, \
    0x75,5,0x95,1,0x81,3, \
    0x05,0x0d,0x09,0x51,0x25,RX_FINGERS-1,0x75,8,0x81,2, \
    0x05,1,0x09,0x30,0x09,0x31,0x26,0xff,0x7f,0x75,16,0x95,2,0x81,2,0xc0
static const uint8_t rx_touch_descriptor[] = {
    0x05,0x0d,0x09,0x04,0xa1,1,
    RX_HID_FINGER,RX_HID_FINGER,RX_HID_FINGER,RX_HID_FINGER,RX_HID_FINGER,
    RX_HID_FINGER,RX_HID_FINGER,RX_HID_FINGER,RX_HID_FINGER,RX_HID_FINGER,
    0x05,0x0d,0x09,0x54,0x25,RX_FINGERS,0x75,8,0x95,1,0x81,2,0xc0
};
static_assert(RX_FINGERS == 10 && RX_REPORT_SIZE == 61, "HID descriptor must match wire format");
#undef RX_HID_FINGER
#endif
#endif
