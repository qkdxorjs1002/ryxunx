/* SPDX-License-Identifier: APSL-2.0 */
#include "ram.h"
struct rx_boot_pages rx_pages;

static int linked_memory(struct rx_boot_record *r, const boot_args *args, int first)
{
    typedef int (*start_t)(const EfiMemoryRange *,unsigned int);
    typedef int (*alloc_t)(unsigned int *);
    typedef int (*high_t)(unsigned int *,int);
    typedef int (*valid_t)(unsigned int);
    typedef unsigned int (*count_t)(void);
    valid_t valid = RX_FN(pmap_valid_page,valid_t);
    count_t remaining = RX_FN(pmap_free_pages,count_t);
    struct rx_boot_pages *p = &rx_pages;
    if (!r->ram_cookie || args->MemoryMap != RX_EFI_MAP_PA ||
        args->MemoryMapSize != sizeof(EfiMemoryRange) ||
        args->MemoryMapDescriptorSize != sizeof(EfiMemoryRange) ||
        args->MemoryMapDescriptorVersion != 1 || args->PhysicalMemorySize != RX_RAM_BYTES)
        return 90;
    if (first) {
        const EfiMemoryRange *map = (const void *)(RX_VM_MIN + args->MemoryMap);
        if (p->cookie || RX_FN(rx_fki_memory_init,start_t)(map,sizeof(*map)) ||
            remaining()!=RX_RAM_PAGES) return 91;
        if (!RX_FN(pmap_next_page,alloc_t)(&p->low) ||
            !RX_FN(pmap_next_page_hi,high_t)(&p->high,0) ||
            RX_FN(pmap_next_page_large,alloc_t)(&p->large) ||
            !RX_FN(pmap_next_page_hi,high_t)(&p->fragment,1)) return 92;
        p->cookie = r->ram_cookie;
    }
    /* The high allocation leaves one partial 2 MiB span. The next
     * high allocation comes from that fragment. Recheck the boundaries
     * before deriving a virtual address from any allocator return. */
    if (p->cookie != r->ram_cookie || p->low != RX_RAM_FIRST ||
        p->high != RX_RAM_LAST || p->large != RX_RAM_LAST+1-2*RX_LARGE_PAGES ||
        p->fragment != RX_RAM_LAST-1 ||
        !valid(p->low) || !valid(p->high) || !valid(p->fragment) ||
        valid(p->low-1) || valid(p->high+1) || valid(RX_VIDEO_PA / RX_RAM_PAGE_BYTES))
        return 93;
    r->ram_free = remaining();
    if (r->ram_free != RX_RAM_PAGES-RX_LARGE_PAGES-3) return 94;
    for (unsigned int i=0; i<RX_LARGE_PAGES; ++i) {
        if (!valid(p->large+i)) return 95;
        volatile uint64_t *v = rx_guest_page(p->large+i);
        uint64_t key = p->cookie ^ (p->large+i);
        const unsigned last = RX_RAM_PAGE_BYTES/sizeof(*v)-1;
        if (first) {
            if (v[0] || v[last]) return 96;
            v[0] = key;
            v[last] = ~key;
        } else if (v[0] != key || v[last] != ~key) {
            return 97;
        }
    }
    return 0;
}
