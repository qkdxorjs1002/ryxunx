/* SPDX-License-Identifier: APSL-2.0 */
/* Small ATT client for the Battery Service exercise. Linux owns the LE
 * connection. The peer channel is a byte stream, so a two-byte LE length
 * precedes every default-MTU ATT packet. Only the PE stores handles. */
#pragma once
#include <stdint.h>
#include "rx_io.h"
#include "../ryxunx_io.h"

#ifdef RX_TEST_ATT
#define RX_STREAM(fn) (fn)
#define RX_DISPATCH rx_fki_chan_dispatch
#else
#define RX_STREAM(fn) ((__typeof__(&fn))RX_XNU_ ## fn)
#define RX_DISPATCH ((unsigned int (*)(unsigned int))RX_XNU_rx_fki_chan_dispatch)
#endif

struct rx_att_client {
    struct rx_att_status status;
    uint16_t first, last, handle;
    uint8_t packet[25], filled;
};
static struct rx_att_client peer;

static void rx_att_notified(void *context)
{
    struct rx_att_client *c = context;
    if (c->status.notifications != UINT32_MAX) ++c->status.notifications;
}

static uint16_t rx_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)p[1]<<8;
}

static void rx_put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value>>8);
}

/* Read By Group Type, Read By Type, and Read Request. No attribute
 * handles are assumed before discovery. Do not trust a remote length. */
static int rx_att_request(struct rx_att_client *c)
{
    uint8_t wire[9] = {7,0,0x10,1,0,255,255,0,0x28};
    if (c->status.phase == 2) {
        wire[2] = 0x08;
        rx_put16(wire+3,c->first);
        rx_put16(wire+5,c->last);
        wire[7] = 0x03;
    } else if (c->status.phase == 3) {
        wire[0] = 3;
        wire[2] = 0x0a;
        rx_put16(wire+3,c->handle);
    } else if (c->status.phase != 1) {
        return 81;
    }
    unsigned int n = wire[0]+2;
    long sent = RX_STREAM(linux64_chan_write)(RX_CHAN_SLOT,wire,n);
    return sent == (long)n ? 0 : 82;
}

static int rx_att_consume(struct rx_att_client *c, const uint8_t *p, unsigned n)
{
    if (c->status.phase == 1) {
        if (n < 8 || p[0] != 0x11 || p[1] != 6 || (n-2)%6) return 83;
        uint16_t prior = 0, first = 0, last = 0;
        for (unsigned i=2; i<n; i+=6) {
            uint16_t a=rx_le16(p+i), b=rx_le16(p+i+2);
            if (a <= prior || b < a) return 83;
            prior = b;
            if (!first && rx_le16(p+i+4) == 0x180f) {
                first=a;
                last=b;
            }
        }
        if (!first || last-first < 2) return 83;
        c->first=first;
        c->last=last;
        c->status.phase=2;
    } else if (c->status.phase == 2) {
        if (n < 9 || p[0] != 0x09 || p[1] != 7 || (n-2)%7) return 84;
        uint16_t prior=c->first, found=0;
        for (unsigned i=2; i<n; i+=7) {
            uint16_t decl=rx_le16(p+i), handle=rx_le16(p+i+3);
            if (decl <= prior || handle <= decl || handle > c->last) return 84;
            prior=handle;
            if (!found && (p[i+2]&2) && rx_le16(p+i+5) == 0x2a19) found=handle;
        }
        if (!found) return 84;
        c->handle=found;
        c->status.phase=3;
    } else if (c->status.phase == 3) {
        if (n != 2 || p[0] != 0x0b || p[1] > 100) return 85;
        c->status.percent=p[1];
        if (++c->status.replies == 3) {
            c->status.phase=4;
            return 0;
        }
    } else {
        return 86;
    }
    return rx_att_request(c);
}

static int rx_att_receive(struct rx_att_client *c)
{
    unsigned long in=0,out=0;
    unsigned int flags=RX_STREAM(linux64_chan_state)(RX_CHAN_SLOT,&in,&out);
    if ((flags & LINUX64_CHAN_HUP) && !in) {
        c->status.disconnected=1;
        /* out is the free space in the TX ring, not a pending byte count. */
        return c->filled || c->status.phase!=4 ? 87 : 0;
    }
    if (!(flags & LINUX64_CHAN_OPEN) || in > sizeof(c->packet)-c->filled) return 88;
    if (!in) return 0; /* The event and the current state can differ. */
    long got=RX_STREAM(linux64_chan_read)(RX_CHAN_SLOT,c->packet+c->filled,in);
    if (got <= 0 || (unsigned long)got > in) return 89;
    c->filled += (uint8_t)got;
    if (c->filled < 2) return 0;
    unsigned int n=rx_le16(c->packet);
    if (!n || n > 23 || c->filled > n+2) return 90;
    if (c->filled != n+2) return 0;
    c->filled=0;
    return rx_att_consume(c,c->packet+2,n);
}

static int rx_att_client(struct rx_att *mail)
{
    int rc;
    if (mail->command == RX_ATT_BEGIN) {
        if (peer.status.phase) return 91;
        peer=(struct rx_att_client){.status={.version=RX_IO_VERSION,.phase=1}};
        if (RX_STREAM(linux64_chan_open)(RX_CHAN_SLOT,rx_att_notified,&peer)) {
            peer.status.phase=0;
            return 92;
        }
        rc=rx_att_request(&peer);
        if (rc) {
            RX_STREAM(linux64_chan_close)(RX_CHAN_SLOT);
            peer.status.phase=0;
        }
    } else if (mail->command == RX_ATT_CLOSE) {
        RX_STREAM(linux64_chan_close)(RX_CHAN_SLOT);
        peer=(struct rx_att_client){0};
        return 0;
    } else if (mail->command == RX_ATT_RECEIVE && peer.status.phase && !peer.status.disconnected) {
        if (RX_DISPATCH(mail->events) != RX_CHAN_EVENT) return 93;
        rc=rx_att_receive(&peer);
    } else {
        return 94;
    }
    mail->report=peer.status;
    return rc;
}
