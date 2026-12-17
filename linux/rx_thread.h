/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_THREAD_H
#define RYXUNX_THREAD_H
/* One CPU at a time executes on these stacks in the early PE. No physical
 * address, user pointer, thread pointer or saved registers leave XNU. */
#define RX_THREAD_VERSION 1
#define RX_THREAD_BYTES 16384
#define RX_THREAD_RESERVE 256
#define RX_THREAD_BASE 0xffffff0102010000
#define RX_THREAD_ENTRY 0xffffff8100102f80
#define RX_THREAD_HOST_MASK 0xffff
#define RX_THREAD_HOST_END 0x7000
#define RX_THREAD_WAIT 0x4000
#ifndef __ASSEMBLY__
struct rx_thread_stats {
    unsigned int version, cpu, saved_bytes, stack_bytes;
    unsigned long long starts, finishes, yields, switches;
};
static inline int rx_thread_valid(const struct rx_thread_stats *s, unsigned int cpu,
                                  int parked)
{
    if (s->version!=RX_THREAD_VERSION || s->cpu!=cpu || !s->starts ||
        s->saved_bytes<64 || s->saved_bytes>RX_THREAD_RESERVE || s->saved_bytes%16 ||
        s->stack_bytes!=RX_THREAD_BYTES || s->finishes>s->starts ||
        s->starts-s->finishes!=(unsigned int)parked ||
        s->yields>(~0ULL>>1) || s->finishes>(~0ULL>>1)-s->yields) return 0;
    return s->switches==2*(s->yields+s->finishes);
}
static inline int rx_thread_progress(const struct rx_thread_stats *s, unsigned int cpu,
                                     unsigned long long jobs, unsigned long long waits,
                                     unsigned long long switches, int fresh, int parked)
{
    return rx_thread_valid(s,cpu,parked) && s->starts==jobs+(unsigned int)fresh &&
           s->yields==waits+(unsigned int)parked && s->switches==switches+2 &&
           s->switches>switches;
}
#endif
#endif
