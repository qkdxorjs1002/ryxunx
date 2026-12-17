/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_DIRECT_TOUCH_H
#define RYXUNX_DIRECT_TOUCH_H
#include <errno.h>
#include <linux/input.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "digitizer.h"

/* Linux type-B direct screen. Do not apply touchpad acceleration, tap
 * emulation, or relative mouse conversion. Refresh every slot after loss
 * of evdev synchronization. A screen and a pad may coexist. */
struct rx_mt {
    int slot, count, right_up, dropped, pending;
    int lo_x, hi_x, lo_y, hi_y;
    int id[RX_FINGERS], x[RX_FINGERS], y[RX_FINGERS];
    uint8_t seq;
    uint8_t packet[RX_PARTS*RX_SLOT];
};

static void rx_mt_clear(struct rx_mt *d)
{
    for (int i=0; i<RX_FINGERS; ++i) d->id[i]=-1;
    d->pending=0;
}

static int rx_mt_get(int fd, int code, int *dst, int count)
{
    int32_t v[RX_FINGERS+1]={0};
    v[0]=code;
    if (ioctl(fd,EVIOCGMTSLOTS(sizeof(v)),v)<0) return -1;
    for (int i=0; i<count; ++i) dst[i]=v[1+i];
    return 0;
}

static int rx_mt_sync(struct rx_mt *d, int fd)
{
    struct input_absinfo slot;
    rx_mt_clear(d);
    if (ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&slot) ||
        rx_mt_get(fd,ABS_MT_POSITION_X,d->x,d->count) ||
        rx_mt_get(fd,ABS_MT_POSITION_Y,d->y,d->count) ||
        rx_mt_get(fd,ABS_MT_TRACKING_ID,d->id,d->count))
        return -1;
    d->slot=slot.value;
    d->dropped=0;
    return 0;
}

static void rx_mt_stage(struct rx_mt *d);

static int rx_mt_probe(struct rx_mt *d, int fd, int right_up)
{
    struct input_absinfo slot,x,y;
    if (ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&slot) || slot.minimum || slot.maximum<0 ||
        ioctl(fd,EVIOCGABS(ABS_MT_POSITION_X),&x) || x.maximum<=x.minimum ||
        ioctl(fd,EVIOCGABS(ABS_MT_POSITION_Y),&y) || y.maximum<=y.minimum)
        return -1;
    d->count=slot.maximum>=RX_FINGERS ? RX_FINGERS : slot.maximum+1;
    d->lo_x=x.minimum; d->hi_x=x.maximum;
    d->lo_y=y.minimum; d->hi_y=y.maximum;
    d->right_up=right_up;
    if (rx_mt_sync(d,fd)) return -1;
    rx_mt_stage(d);
    return 0;
}

static void rx_mt_stage(struct rx_mt *d)
{
    struct rx_touch_frame frame={0};
    for (int i=0; i<RX_FINGERS; ++i)
        rx_set_finger(&frame,i,d->id[i]>=0,rx_touch_axis(d->x[i],d->lo_x,d->hi_x),
                      rx_touch_axis(d->y[i],d->lo_y,d->hi_y),d->right_up);
    rx_encode_touch(&frame,d->seq,d->packet);
    d->pending=1;
}

/* Submit a whole frame or none. Leave pending set for retry if the ring
 * is full. In particular a final lift must survive transient backpressure. */
static int rx_mt_flush(struct rx_mt *d, int out)
{
    if (!d->pending) return 0;
    ssize_t n=write(out,d->packet,sizeof(d->packet));
    if (n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    if (n!=(ssize_t)sizeof(d->packet)) return -1;
    d->pending=0;
    ++d->seq;
    return 0;
}

static void rx_mt_release(struct rx_mt *d, int out)
{
    rx_mt_clear(d);
    rx_mt_stage(d);
    for (int i=0; i<10 && d->pending; ++i) {
        if (rx_mt_flush(d,out)) break;
        if (d->pending) usleep(2000);
    }
}

static int rx_mt_event(struct rx_mt *d, int fd, const struct input_event *e, int out)
{
    if (e->type==EV_SYN && e->code==SYN_DROPPED) {
        d->dropped=1;
        d->pending=0;
    } else if (e->type==EV_SYN && e->code==SYN_REPORT) {
        if (d->dropped && rx_mt_sync(d,fd)) {
            rx_mt_release(d,out);
            return -1;
        }
        rx_mt_stage(d);
        return rx_mt_flush(d,out);
    } else if (!d->dropped && e->type==EV_ABS) {
        if (e->code==ABS_MT_SLOT) d->slot=e->value;
        else if (d->slot>=0 && d->slot<d->count) {
            if (e->code==ABS_MT_TRACKING_ID) d->id[d->slot]=e->value;
            if (e->code==ABS_MT_POSITION_X) d->x[d->slot]=e->value;
            if (e->code==ABS_MT_POSITION_Y) d->y[d->slot]=e->value;
        }
    }
    return 0;
}
#endif
