// SPDX-License-Identifier: APSL-2.0
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "rx_memory.h"
typedef unsigned int ppnum_t;
typedef int boolean_t;
typedef int kern_return_t;
#define FALSE 0
#define TRUE 1
#define KERN_FAILURE 5
#define KERN_SUCCESS 0
#define I386_PGSHIFT 12
#define PAGE_SHIFT I386_PGSHIFT
#define I386_LPGBYTES (2*1024*1024)
#define I386_LPGMASK (I386_LPGBYTES-1)
#define kEfiConventionalMemory 7
#define EFI_MEMORY_WB 8ULL
static unsigned pmap_memory_region_current, pmap_memory_region_count;
static unsigned pmap_reserved_range_indices[32], pmap_reserved_pages_allocated;
static unsigned pmap_reserved_ranges, pmap_last_reserved_range_index;
static ppnum_t max_ppnum;
static uint64_t first_avail, avail_start, avail_end, avail_remaining;
static uint64_t mem_actual, max_mem_actual, max_mem, sane_size, mem_size;
#include "pmap-allocator.h"
pmap_memory_region_t pmap_memory_regions[128];
#include "ryxunx_memory.inc"

static uint8_t seen[RX_RAM_PAGES];
static void claim(ppnum_t pn)
{
    assert(pmap_valid_page(pn) && pn >= RX_RAM_FIRST && pn <= RX_RAM_LAST);
    assert(!seen[pn-RX_RAM_FIRST]++);
}

int main(void)
{
    EfiMemoryRange map = {.PhysicalStart=RX_RAM_PA, .NumberOfPages=RX_RAM_PAGES,
                          .Type=RX_EFI_RAM, .Attribute=RX_EFI_WB};
    assert(rx_fki_memory_init(NULL,sizeof(map))<0);
    assert(rx_fki_memory_init(&map,sizeof(map)-1)<0);
    for (unsigned i=0; i<sizeof(map); ++i) {
        EfiMemoryRange bad = map;
        ((unsigned char *)&bad)[i]^=1;
        assert(rx_fki_memory_init(&bad,sizeof(bad))<0 && !pmap_free_pages());
    }
    assert(!rx_fki_memory_init(&map,sizeof(map)));
    assert(rx_fki_memory_init(&map,sizeof(map))<0);
    assert(pmap_free_pages()==RX_RAM_PAGES && !pmap_valid_page(RX_RAM_FIRST-1) &&
           !pmap_valid_page(RX_RAM_LAST+1) && avail_end-avail_start==RX_RAM_BYTES);
    ppnum_t pn;
    assert(pmap_next_page(&pn) && pn == RX_RAM_FIRST); claim(pn);
    assert(pmap_next_page_hi(&pn, FALSE) && pn == RX_RAM_LAST); claim(pn);
    assert(!pmap_next_page_large(&pn) && pn==RX_RAM_LAST+1-2*RX_LARGE_PAGES);
    for (unsigned i=0;i<RX_LARGE_PAGES;i++) claim(pn+i);
    assert(pmap_next_page_hi(&pn, TRUE) && pn==RX_RAM_LAST-1); claim(pn);
    while (pmap_next_page_large(&pn)==KERN_SUCCESS) {
        assert(!(pn % RX_LARGE_PAGES));
        for (unsigned i=0;i<RX_LARGE_PAGES;i++) claim(pn+i);
    }
    while (pmap_free_pages()) {
        unsigned before = pmap_free_pages();
        assert((before&1) ? pmap_next_page(&pn) : pmap_next_page_hi(&pn,FALSE));
        assert(pmap_free_pages()+1 == before);
        claim(pn);
    }
    assert(!pmap_next_page(&pn) && !pmap_next_page_hi(&pn,TRUE) &&
           pmap_next_page_large(&pn)==KERN_FAILURE && max_ppnum==RX_RAM_LAST);
    for (unsigned i=0;i<RX_RAM_PAGES;i++) assert(seen[i]==1);
    puts("RX PASS XNU boot allocator 16384 distinct pages, low/high/large, fragments, exhaustion, map rejection");
}
