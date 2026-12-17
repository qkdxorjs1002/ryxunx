/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_VENUS_H
#define RYXUNX_VENUS_H
/* The public xnudrm protocol transports Linux ioctl numbers, not Darwin
 * ioctl values. vm/gpu/compare.c checks these against the Linux UAPI. */
#define RX_VENUS_VERSION 1u
#define RX_VENUS_ID 4u
#define RX_VENUS_REQUIRED 0x5eu /* bits 1,2,3,4 and 6 of the parameter vector */
#define RX_VENUS_PARAM 0x43u
#define RX_VENUS_CAPS 0x49u
#define RX_VENUS_CONTEXT 0x4bu
#define RX_VENUS_CALLS 11u
#define RX_VENUS_CAP_WORDS 40u

struct rx_venus_status {
    unsigned int version, calls, features, capsets;
    unsigned int wire, xml, serialization, protocol;
    unsigned int mask_hash, context;
    int error;
    unsigned int reserved;
};
static inline unsigned int rx_venus_hash(const unsigned int *cap)
{
    unsigned int value=2166136261u;
    for (unsigned int i=0; i<RX_VENUS_CAP_WORDS; ++i) {
        value ^= cap[i];
        value *= 16777619u;
    }
    return value;
}
static inline int rx_venus_valid(const struct rx_venus_status *s)
{
    return s->version==RX_VENUS_VERSION && !s->error && !s->reserved &&
           s->calls==RX_VENUS_CALLS && s->wire && s->xml && s->protocol &&
           !(s->features & ~0x7eu) && (s->features & RX_VENUS_REQUIRED)==RX_VENUS_REQUIRED &&
           (s->capsets & (1u<<RX_VENUS_ID)) && s->context==RX_VENUS_ID;
}
#endif
