/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_H4_H
#define RYXUNX_H4_H
#include <stdint.h>
#include <stddef.h>
#define RX_H4_MAX (5u+65535u)

/* HCI UART transport, spec Vol 4 Part A. A stream read may be shorter
 * than one packet, or hold several. HCI user sockets are packet based.
 * Return the full frame length once its header is available. */
static inline int rx_h4_length(const uint8_t *p, size_t n, int from_host)
{
    if (!n) return 0;
    switch (p[0]) {
    case 1: /* command */
        if (!from_host) return -1;
        return n<4 ? 0 : 4+p[3];
    case 2: /* ACL */
        return n<5 ? 0 : 5+p[3]+256*p[4];
    case 3: /* synchronous */
        return n<4 ? 0 : 4+p[3];
    case 4: /* event */
        if (from_host) return -1;
        return n<3 ? 0 : 3+p[2];
    case 5: /* ISO */
        return n<5 ? 0 : 5+p[3]+256*(p[4]&63);
    default:
        return -1;
    }
}

/* Bluetooth Core Vol 4, Part E 7.7.65.2. Count only complete legacy LE
 * Advertising Reports. Do not log addresses, names, payloads or RSSI. */
static inline int rx_h4_advertising(const uint8_t *p, size_t n)
{
    if (n<15 || n>258 || p[0]!=4 || p[1]!=0x3e || (size_t)p[2]+3!=n ||
        p[3]!=2 || !p[4] || p[4]>25) return 0;
    size_t at=5;
    for (unsigned i=0; i<p[4]; i++) {
        if (n-at<10 || p[at]>4 || p[at+1]>3 || p[at+8]>31 ||
            p[at+8]>n-at-10) return 0;
        at+=10+p[at+8];
    }
    return at==n;
}
#endif
