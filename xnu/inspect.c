// SPDX-License-Identifier: APSL-2.0
/* Run the same x86_64 parser and segment placement as the kernel module,
 * without executable mappings. This accepts a thin kernel, not an IMG4. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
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

static int hib_test(void)
{
    struct sample {
        struct mh64 h;
        struct seg64 seg;
        struct sect64 text;
        struct lc lc;
        unsigned int flavor, count;
        u64_t regs[21];
        struct symtab_lc sym;
        struct nlist64 item;
        char names[16];
        unsigned char code[16];
    } s = {0};
    struct xnu_image img;
    const u64_t base = 0xffffff8000100000ULL;
    const u64_t start = base + offsetof(struct sample, code);
    s.h = (struct mh64){MH_MAGIC_64, 0x1000007, 3, 2, 3,
            offsetof(struct sample, item)-sizeof(s.h), 0, 0};
    s.seg = (struct seg64){LC_SEGMENT_64, sizeof(s.seg)+sizeof(s.text),
                           "__HIB", base, 4096, 0, sizeof(s), 3, 3, 1, 0};
    strcpy(s.text.sectname, "__text");
    strcpy(s.text.segname, "__HIB");
    s.text.addr = s.regs[16] = start;
    s.text.offset = offsetof(struct sample, code);
    s.text.size = sizeof(s.code);
    s.lc = (struct lc){LC_UNIXTHREAD,16+sizeof(s.regs)};
    s.flavor = 4;
    s.count = 42;
    s.sym = (struct symtab_lc){LC_SYMTAB, sizeof(s.sym), offsetof(struct sample, item), 1,
                               offsetof(struct sample, names), sizeof(s.names)};
    s.item = (struct nlist64){1, 0xf, 1, 0, start};
    strcpy(s.names+1,"__start");
    if (macho_load(&img, &s, sizeof(s), ~0UL) || img.entry != start) return 1;
#define HIB_REJECT(field, value) do { \
    struct sample bad = s; bad.field = (value); \
    if (!macho_load(&img, &bad, sizeof(bad), ~0UL)) return 1; \
} while (0)
    HIB_REJECT(item.n_value, start+1);
    HIB_REJECT(item.n_strx, 0);
    HIB_REJECT(text.offset, 0);
    HIB_REJECT(text.addr, start+1);
    HIB_REJECT(text.sectname[2], 'b');
    HIB_REJECT(text.flags, 1);
    HIB_REJECT(text.size, UINT64_MAX);
    HIB_REJECT(seg.segname[2], 'K');
    HIB_REJECT(sym.symoff, 1);
    HIB_REJECT(h.filetype, MH_FILESET);
    puts("RX PASS standalone __HIB,__text and symbol consistency (data only)");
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
    return hib_test();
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
