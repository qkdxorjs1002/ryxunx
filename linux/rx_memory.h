/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_MEMORY_H
#define RYXUNX_MEMORY_H
/* The VM's bootstrap memory bank. Every address here is a guest PA.
 * No relationship to the underlying Linux page frame numbers. */
#define RX_RAM_PA 0x20000000ULL
#define RX_EFI_MAP_PA 0x18000000U
#define RX_RAM_PAGE_BYTES 4096U
#define RX_RAM_PAGES 16384U
#define RX_RAM_BYTES (RX_RAM_PAGES * RX_RAM_PAGE_BYTES)
#define RX_LARGE_PAGES 512U
#define RX_RAM_FIRST (RX_RAM_PA / RX_RAM_PAGE_BYTES)
#define RX_RAM_LAST (RX_RAM_FIRST + RX_RAM_PAGES - 1)
#define RX_EFI_RAM 7U
#define RX_EFI_WB 8ULL
/* Standard EFI_MEMORY_DESCRIPTOR, version 1. */
struct rx_efi_range {
    unsigned int type, pad;
    unsigned long long physical, virtual_start, pages, attribute;
};
_Static_assert(sizeof(struct rx_efi_range) == 40, "EFI memory range");
_Static_assert(!(RX_RAM_FIRST % RX_LARGE_PAGES) && !(RX_RAM_PAGES % RX_LARGE_PAGES),
               "large guest page alignment");
#endif
