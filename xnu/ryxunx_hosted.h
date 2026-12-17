/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_HOSTED_H
#define RYXUNX_HOSTED_H
#include <stdint.h>

/* Only values cross this boundary. In particular, the Linux loader never
 * sees the kernel's cpu_info pointers. Version and size travel together. */
#define RX_MACHINE_VERSION 1U
struct rx_xnu_machine {
    uint32_t version, size;
    uint32_t family, signature, subtype, apic;
    uint32_t threads, cores, thread_slots, core_slots;
    uint32_t cache_line, mask_offset;
    uint64_t tsc_hz, reference_hz, elapsed_ns, elapsed_tsc;
};
_Static_assert(sizeof(struct rx_xnu_machine) == 80, "machine handoff");
#endif
