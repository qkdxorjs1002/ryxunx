/* SPDX-License-Identifier: APSL-2.0 */
/* Part of i386_vm_init.c. The hosted early bootstrap has a single
 * Linux-backed RAM bank. Linux owns the hardware page tables. Only
 * this address-space's EFI conventional pages enter the XNU allocator.
 * This entry is never part of standalone XNU's startup sequence. */
#include "rx_memory.h"

_Static_assert(sizeof(EfiMemoryRange) == sizeof(struct rx_efi_range), "EFI map ABI");
_Static_assert(kEfiConventionalMemory == RX_EFI_RAM && EFI_MEMORY_WB == RX_EFI_WB,
               "EFI descriptor type or attributes");
_Static_assert((1U << I386_PGSHIFT) == RX_RAM_PAGE_BYTES && LG_PPNUM_PAGES == RX_LARGE_PAGES,
               "x86 page sizes");

__attribute__((used,noinline)) static int
rx_fki_memory_init(const EfiMemoryRange *descriptor, unsigned int size)
{
    if (!descriptor || size != sizeof(*descriptor) ||
        descriptor->Type != kEfiConventionalMemory || descriptor->Pad ||
        descriptor->PhysicalStart != RX_RAM_PA || descriptor->VirtualStart ||
        descriptor->NumberOfPages != RX_RAM_PAGES || descriptor->Attribute != EFI_MEMORY_WB)
        return -1;
    if (pmap_memory_region_count || pmap_memory_region_current || avail_remaining ||
        pmap_last_reserved_range_index || pmap_reserved_ranges || max_ppnum)
        return -2;

    ppnum_t first = (ppnum_t)(descriptor->PhysicalStart >> I386_PGSHIFT);
    ppnum_t last = first + (ppnum_t)descriptor->NumberOfPages - 1;
    pmap_memory_region_t *region = &pmap_memory_regions[0];
    region->base = region->alloc_up = first;
    region->end = region->alloc_down = last;
    RESET_FRAG(region);
    region->type = descriptor->Type;
    region->attribute = descriptor->Attribute;
    first_avail = avail_start = descriptor->PhysicalStart;
    avail_end = descriptor->PhysicalStart + RX_RAM_BYTES;
    avail_remaining = descriptor->NumberOfPages;
    mem_actual = max_mem_actual = max_mem = sane_size = mem_size = RX_RAM_BYTES;
    pmap_memory_region_count = 1;
    return 0;
}
