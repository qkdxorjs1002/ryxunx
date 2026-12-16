// SPDX-License-Identifier: APSL-2.0
/* Run the same x86_64 parser and segment placement as the kernel module,
 * without executable mappings. This accepts a thin kernel, not an IMG4. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "macho.h"

static int verify(const unsigned char *file, size_t length)
{
    struct xnu_image img;
    int rc = macho_load(&img, file, length, ~0UL);
    if (rc) {
        fprintf(stderr, "Not a supported thin x86_64 XNU Mach-O (rc=%d)\n", rc);
        return 1;
    }
    size_t span = img.vmhigh - img.vmlow;
    unsigned char *buf = calloc(1, span);
    if (!buf) return 1;
    if (macho_copy(&img, buf)) {
        free(buf);
        return 1;
    }
    printf("RX IMAGE type=%u span=%zu entry_offset=0x%llx loaded=1 executed=0\n",
           img.filetype, span, img.entry - img.vmlow);
    free(buf);
    return 0;
}

static int selftest(void)
{
    struct sample {
        struct mh64 h;
        struct seg64 seg;
        struct lc lc;
        unsigned int flavor, count;
        u64_t regs[21];
        unsigned char code[16];
    } s = {0};
    struct xnu_image image;
    const u64_t base = 0xffffff8000200000ULL;
    s.h = (struct mh64){MH_MAGIC_64, 0x1000007, 3, 2, 2,
            sizeof(s.seg)+sizeof(s.lc)+8+sizeof(s.regs), 0, 0};
    s.seg = (struct seg64){LC_SEGMENT_64, sizeof(s.seg), "__TEXT", base, 4096,
                           0, sizeof(s), 5, 5, 0, 0};
    s.lc = (struct lc){LC_UNIXTHREAD, 16+sizeof(s.regs)};
    s.flavor = 4;
    s.count = 42;
    s.regs[16] = base + sizeof(s) - sizeof(s.code);
    s.code[0] = 0xc3;
    unsigned char buf[4096] = {0};
    if (macho_load(&image, &s, sizeof(s), ~0UL) ||
        image.entry != s.regs[16] || macho_copy(&image, buf) ||
        buf[image.entry-base] != s.code[0] || buf[sizeof(s)]) return 1;
    for (size_t i=0; i<sizeof(s); ++i)
        if (!macho_load(&image, &s, i, ~0UL)) return 1;
#define REJECT(field, value) do { \
    struct sample bad=s; bad.field=(value); \
    if (!macho_load(&image, &bad, sizeof(bad), ~0UL)) { \
        fprintf(stderr, "accepted invalid %s\\n", #field); return 1; } \
} while (0)
    REJECT(h.cputype, 0x100000c); REJECT(h.filetype, 1);
    REJECT(flavor, 6); REJECT(count, 41); REJECT(lc.cmdsize, 16);
    REJECT(regs[16], base+sizeof(s)); REJECT(seg.initprot, 3);
    REJECT(seg.vmaddr, UINT64_MAX-15); REJECT(seg.fileoff, UINT64_MAX-1);
    REJECT(seg.vmsize, 1ULL<<32); REJECT(h.ncmds, 1); REJECT(h.sizeofcmds, 8);
    puts("RX PASS x86_64 Mach-O RIP, bounds, architecture, zero-fill, non-executable rejection");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "--selftest")) return selftest();
    int fd = open(argv[1], O_RDONLY);
    struct stat st;
    if (fd<0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size<32 ||
        st.st_size > (512LL<<20)) {
        fprintf(stderr, "Require a regular kernel file of at most 512 MiB\n");
        return 2;
    }
    void *map = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) { perror("mmap"); return 2; }
    int rc = verify(map, st.st_size);
    munmap(map, st.st_size);
    close(fd);
    return rc;
}
