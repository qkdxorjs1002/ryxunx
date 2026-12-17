// SPDX-License-Identifier: APSL-2.0
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <pexpert/i386/boot.h>
#include "macho.h"
#include "xrt.h"

#define VM_BASE 0xffffff8000000000ULL
#define LOADER 0x20000000u
#define PAGE 4096u
#define ROUND(x) (((x) + PAGE - 1) & ~(PAGE - 1))
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint8_t u8;

static inline void out(uint16_t port, u8 byte) {
    __asm__ volatile("outb %0,%1" :: "a"(byte), "Nd"(port));
}
static inline u8 in(uint16_t port) {
    u8 byte;
    __asm__ volatile("inb %1,%0" : "=a"(byte) : "Nd"(port));
    return byte;
}
static __attribute__((noreturn)) void stop(const char *s);
static void zero(void *dst, u32 len) {
    u8 *p=dst;
    while (len--) *p++=0;
}
static void entropy(u32 seed[16]) {
    u32 a=1,b,c,d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(c & (1u<<30))) stop("RDRAND required by VM loader");
    for (unsigned i=0; i<16; ++i) {
        u8 ok;
        for (int n=0; n<16; ++n) {
            __asm__ volatile("rdrand %0; setc %1" : "=r"(seed[i]), "=qm"(ok) :: "cc");
            if (ok) break;
        }
        if (!ok) stop("Firmware entropy unavailable");
    }
}

static u8 *dt, *limit;
static void append(const void *src, unsigned len) {
    if (len > (unsigned)(limit-dt)) stop("Device tree overflow");
    x_memcpy(dt, src, len);
    dt += (len + 3) & ~3u;
}
static void prop(const char *name, const void *value, unsigned len) {
    char field[32]={};
    if (x_strlen(name) >= sizeof(field)) stop("Bad device tree key");
    x_memcpy(field,name,x_strlen(name));
    append(field,32); append(&len,4); append(value,len);
}
static void node(const char *name, unsigned props, unsigned children) {
    u32 counts[]={props+1, children};
    append(counts,8);
    prop("name",name,x_strlen(name)+1);
}
struct acpi_table { u8 guid[16]; u64 ptr; };
struct firmware_info {
    struct acpi_table smbios, smbios3;
    u32 revision, vendor_length;
    uint16_t vendor[64];
    u64 tsc_hz;
    const u8 *boot_seed;
};
static void config_node(const char *name, const char *alias, const struct acpi_table *item) {
    node(name,3,0);
    prop("guid",item->guid,sizeof(item->guid));
    prop("table",&item->ptr,sizeof(item->ptr));
    prop("alias",alias,x_strlen(alias)+1);
}
static void tree(boot_args *ba, u32 rd, u32 length, const struct acpi_table *cfg,
                 u64 runtime, const u8 *system_id, const struct firmware_info *fw) {
    u32 seed[16];
    u64 extent[]={rd,length};
    if (fw && fw->boot_seed) x_memcpy(seed,fw->boot_seed,sizeof(seed));
    else entropy(seed);
    dt=(u8 *)(uintptr_t)ba->deviceTreeP;
    limit=dt+PAGE;
    node("device-tree",3,2);
    /* The platform is ACPI-backed (see acpi()); retain the machine
     * identity in model separately from its IOKit matching class. */
    const char platform[]="ACPI";
    const char model[]="ryxunx,QEMU";
    /* The VM uses Q35/ICH9. Give IOKit consumers a NUL-terminated
     * board identity, distinct from both model and matching class. */
    const char board[]="QEMU-Q35";
    prop("model",model,sizeof(model));
    prop("board-id",board,sizeof(board));
    prop("compatible",platform,sizeof(platform));
    node("chosen",1,1);
    prop("random-seed",seed,sizeof(seed));
    for (unsigned i=0; i<16; ++i) ((volatile u32 *)seed)[i]=0;
    node("memory-map",length ? 1 : 0,0);
    if (length) prop("RAMDisk",extent,sizeof(extent));
    node("efi",fw ? 3 : 1,runtime ? 3 : 2);
    prop("firmware-abi","EFI64",6);
    if (fw) {
        prop("firmware-revision",&fw->revision,sizeof(fw->revision));
        prop("firmware-vendor",fw->vendor,fw->vendor_length);
    }
    node("platform",1+(system_id!=NULL)+(fw && fw->tsc_hz),0);
    prop("FSBFrequency",&ba->FSBFrequency,sizeof(ba->FSBFrequency));
    if (system_id) prop("system-id",system_id,16);
    if (fw && fw->tsc_hz) prop("TSCFrequency",&fw->tsc_hz,sizeof(fw->tsc_hz));
    /* Both the early platform expert and the later IOKit ACPI service
     * need the same firmware discovery result, through distinct ABIs. */
    if (runtime) {
        node("runtime-services",1,0);
        prop("table",&runtime,sizeof(runtime));
    }
    node("configuration-table",0,1+(fw && fw->smbios.ptr)+(fw && fw->smbios3.ptr));
    config_node(cfg->guid[0] == 0x71 ? "8868E871-E4F1-11D3-BC22-0080C73C8881" :
                                      "EB9D2D30-2D88-11D3-9A16-0090273FC14D","ACPI",cfg);
    if (fw && fw->smbios.ptr)
        config_node("EB9D2D31-2D88-11D3-9A16-0090273FC14D","SMBIOS",&fw->smbios);
    if (fw && fw->smbios3.ptr)
        config_node("F2FD1544-9794-4A2C-992E-E5BBCF20E394","SMBIOS3",&fw->smbios3);
    ba->deviceTreeLength=(u32)(uintptr_t)dt-ba->deviceTreeP;
}

static u64 collection(const struct xnu_image *image) {
    const struct mh64 *h=(const void*)image->file;
    const struct lc *cmd=(const void*)(h+1);
    for (u32 i=0; i<h->ncmds; ++i) {
        if (cmd->cmd==LC_SEGMENT_64) {
            const struct seg64 *s=(const void*)cmd;
            if (!s->fileoff && s->filesize>=sizeof(*h)+h->sizeofcmds &&
                !x_strncmp(s->segname,"__TEXT",16)) return s->vmaddr;
        }
        cmd=(const void*)((const u8*)cmd+cmd->cmdsize);
    }
    stop("Missing KC headers");
}
