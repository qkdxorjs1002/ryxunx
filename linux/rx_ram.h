/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_RX_RAM_H
#define RYXUNX_RX_RAM_H
/* Owned by a single rx_world. The RAM bank exists before the first
 * foreign CPU entry and cannot be freed until all visits have finished.
 * It is separate from the physically contiguous FKI device channel. */
#include "rx_memory.h"
#define RX_PHYS_BASE 0xffffff8000000000UL
static unsigned int ram_checks, ram_free_pages;
module_param(ram_checks, uint, 0444);
module_param(ram_free_pages, uint, 0444);

static int ram_prepare(struct rx_world *w)
{
	struct rx_efi_range *range;

	BUILD_BUG_ON(PAGE_SIZE != RX_RAM_PAGE_BYTES);
	BUILD_BUG_ON(RX_XNU_LOW + RX_XNU_BYTES > RX_PHYS_BASE + RX_EFI_MAP_PA);
	BUILD_BUG_ON(RX_EFI_MAP_PA + PAGE_SIZE > RX_XNU_TREE_ALIAS - RX_PHYS_BASE);
	BUILD_BUG_ON(RX_VIDEO_PA + RX_VIDEO_BYTES > RX_RAM_PA);
	w->ram = vzalloc(PAGE_SIZE + RX_RAM_BYTES);
	if (!w->ram)
		return -ENOMEM;
	range = w->ram;
	range->type = RX_EFI_RAM;
	range->physical = RX_RAM_PA;
	range->pages = RX_RAM_PAGES;
	range->attribute = RX_EFI_WB;
	w->ram_cookie = get_random_u64() | 1;
	return 0;
}

static int ram_map(struct rx_world *w)
{
	int rc;
	unsigned long offset;

	rc = map(w, RX_PHYS_BASE + RX_EFI_MAP_PA,
			 PFN_PHYS(vmalloc_to_pfn(w->ram)), RX_DATA);
	if (rc)
		return rc;
	for (offset = 0; offset < RX_RAM_BYTES; offset += PAGE_SIZE) {
		unsigned long pfn = vmalloc_to_pfn(w->ram + PAGE_SIZE + offset);

		rc = map(w, RX_PHYS_BASE + RX_RAM_PA + offset, PFN_PHYS(pfn), RX_WRITE);
		if (rc)
			return rc;
		cond_resched();
	}
	return 0;
}

/* Use only offsets derived from the host bank, never a guest pointer.
 * Check both on-disk headers and every Linux page under the allocated
 * guest large page. A guest large page is not a host huge page. */
static int ram_verify(struct rx_world *w, const struct rx_boot_record *r)
{
	const u8 *first = w->ram + PAGE_SIZE;
	const u8 *last = first + RX_RAM_BYTES - PAGE_SIZE;
	unsigned int i;

	if (r->ram_cookie != w->ram_cookie ||
		r->ram_free != RX_RAM_PAGES - RX_LARGE_PAGES - 3 ||
		memcmp(first, r->sector, sizeof(r->sector)) ||
		memcmp(last, "EFI PART", 8) || memcmp(first + 56, last + 56, 16) ||
		memcmp(first + 24, last + 32, 8) || memcmp(first + 32, last + 24, 8))
		return -EPROTO;
	for (i = RX_RAM_PAGES - 2 * RX_LARGE_PAGES; i < RX_RAM_PAGES - RX_LARGE_PAGES; i++) {
		const u64 *page = (const u64 *)(first + i * PAGE_SIZE);
		u64 key = w->ram_cookie ^ (RX_RAM_FIRST + i);

		if (*page != key || page[PAGE_SIZE / sizeof(*page) - 1] != ~key)
			return -EIO;
	}
	ram_free_pages = r->ram_free;
	ram_checks++;
	return 0;
}
#endif
