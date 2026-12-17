/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_PE_RAM_H
#define RYXUNX_PE_RAM_H
#include "rx_memory.h"
#include <stdint.h>
/* Only visible in the guest. The page numbers below are allocated
 * by the kernel's native bootstrap allocator, never by the harness. */
struct rx_boot_pages {
    unsigned int low, high, large, fragment;
    uint64_t cookie;
};
extern struct rx_boot_pages rx_pages;
static inline void *rx_guest_page(unsigned int pn)
{
    return (void *)(0xffffff8000000000ULL + (uint64_t)pn * RX_RAM_PAGE_BYTES);
}
#endif
