// SPDX-License-Identifier: APSL-2.0
/*
 * QEMU Multiboot v1 to the public Intel XNU boot_args contract.
 * For the isolated kernel bring-up VM only. Use an intact MH_FILESET.
 * The regular Linux host must never jump through the native 32-bit reset
 * path (it assumes it owns the MMU, interrupts and physical memory).
 */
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

struct multiboot {
    u32 flags, lower_kb, upper_kb, device;
    const char *cmdline;
    u32 count;
    struct module *modules;
};
struct module { u32 begin, end, line, reserved; };
static unsigned cursor;
static inline void out(uint16_t port, u8 byte) {
    __asm__ volatile("outb %0,%1" :: "a"(byte), "Nd"(port));
}
static inline u8 in(uint16_t port) {
    u8 byte;
    __asm__ volatile("inb %1,%0" : "=a"(byte) : "Nd"(port));
    return byte;
}
static void logline(const char *s) {
    volatile uint16_t *vga = (void *)0xb8000;
    for (; *s; ++s) {
        while (!(in(0x3fd) & 0x20)) {}
        out(0x3f8, *s);
        if (cursor < 80*25) vga[cursor++] = 0x0f00 | (u8)*s;
    }
    cursor += 80 - cursor % 80;
    out(0x3f8, '\n');
}
static __attribute__((noreturn)) void stop(const char *s) {
    logline(s);
    for (;;) __asm__ volatile("hlt");
}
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
static void tree(boot_args *ba, u32 rd, u32 length, const struct acpi_table *cfg) {
    u32 seed[16];
    u64 extent[]={rd,length};
    entropy(seed);
    dt=(u8 *)ba->deviceTreeP;
    limit=dt+PAGE;
    node("device-tree",2,2);
    /* The platform is ACPI-backed (see acpi()); retain the machine
     * identity in model separately from its IOKit matching class. */
    const char platform[]="ACPI";
    const char model[]="ryxunx,QEMU";
    prop("model",model,sizeof(model));
    prop("compatible",platform,sizeof(platform));
    node("chosen",1,1);
    prop("random-seed",seed,sizeof(seed));
    node("memory-map",length ? 1 : 0,0);
    if (length) prop("RAMDisk",extent,sizeof(extent));
    node("efi",1,2);
    prop("firmware-abi","EFI64",6);
    node("platform",1,0);
    prop("FSBFrequency",&ba->FSBFrequency,sizeof(ba->FSBFrequency));
    /* Both the early platform expert and the later IOKit ACPI service
     * need the same firmware discovery result, through distinct ABIs. */
    node("configuration-table",0,1);
    node(cfg->guid[0] == 0x71 ? "8868E871-E4F1-11D3-BC22-0080C73C8881" :
                               "EB9D2D30-2D88-11D3-9A16-0090273FC14D",3,0);
    prop("guid",cfg->guid,sizeof(cfg->guid));
    prop("table",&cfg->ptr,sizeof(cfg->ptr));
    prop("alias","ACPI",5);
    ba->deviceTreeLength=(u32)dt-ba->deviceTreeP;
}

struct efi_header { u64 signature; u32 revision, length, crc, reserved; };
struct est { struct efi_header h; u64 vendor; u32 revision, pad; u64 io[6], runtime, boot, count, config; };
_Static_assert(sizeof(struct est)==120 && sizeof(EfiMemoryRange)==40, "EFI ABI");
_Static_assert(offsetof(boot_args,KC_hdrs_vaddr)==1256, "XNU boot_args ABI");
static u32 crc32(const void *bytes, unsigned count) {
    const u8 *p=bytes;
    u32 v=~0u;
    while (count--) {
        v ^= *p++;
        for (int bit=0; bit<8; ++bit) v=(v>>1) ^ (0xedb88320u & -(v&1));
    }
    return ~v;
}
static int checksum(const u8 *p, unsigned n) {
    u8 sum=0;
    while (n--) sum+=*p++;
    return sum==0;
}
/* Export the real SeaBIOS ACPI root via an EFI configuration table. No
 * runtime services are advertised by this multiboot loader. */
static void acpi(struct est *table) {
    static const u8 v1[16]={0x30,0x2d,0x9d,0xeb,0x88,0x2d,0xd3,0x11,0x9a,0x16,0x00,0x90,0x27,0x3f,0xc1,0x4d};
    static const u8 v2[16]={0x71,0xe8,0x68,0x88,0xf1,0xe4,0xd3,0x11,0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81};
    struct acpi_table *cfg=(void *)(table+1);
    for (u32 addr=0xe0000; addr<=0x100000-36; addr+=16) {
        const u8 *p=(const u8 *)addr;
        if (x_strncmp((const char*)p,"RSD PTR ",8) || !checksum(p,20)) continue;
        int modern=p[15]>=2;
        if (modern && !checksum(p,36)) continue;
        x_memcpy(cfg->guid,modern?v2:v1,16);
        cfg->ptr=(u32)(cfg+1);
        x_memcpy(cfg+1,p,modern?36:20);
        table->count=1;
        table->config=(u32)cfg;
        table->h.signature=0x5453595320494249ULL;
        table->h.revision=0x20046;
        table->h.length=sizeof(*table);
        table->h.crc=crc32(table,sizeof(*table));
        return;
    }
    stop("No valid ACPI root in BIOS");
}
static void range(boot_args *ba, u32 type, u32 lo, u32 hi) {
    if (lo>=hi) return;
    EfiMemoryRange *r=(void*)(ba->MemoryMap+ba->MemoryMapSize);
    r->Type=type; r->PhysicalStart=lo; r->NumberOfPages=(hi-lo)/PAGE; r->Attribute=15;
    ba->MemoryMapSize+=sizeof(*r);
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

__attribute__((noreturn)) void boot(u32 magic, struct multiboot *mb) {
    out(0x3f9,0); out(0x3fb,3);
    for (int i=0; i<2000; ++i) ((volatile uint16_t*)0xb8000)[i]=0x0720;
    logline("ryxunx / isolated Intel XNU kernel test");
    if (magic!=0x2badb002 || (mb->flags & 9)!=9 || mb->count<1 || mb->count>2)
        stop("Need memory size and kernel collection");
    struct module *mod=mb->modules;
    struct xnu_image img;
    u64 top=0x100000ULL+((u64)mb->upper_kb<<10);
    if (top>0xfffff000ULL || top<LOADER+0x1000000 ||
        mod[0].begin<LOADER || mod[0].end<=mod[0].begin || mod[0].end>top)
        stop("Invalid Multiboot placement");
    if (macho_load(&img,(const void*)mod[0].begin,mod[0].end-mod[0].begin,~0UL) ||
        img.filetype!=MH_FILESET || img.vmlow < VM_BASE+0x100000 ||
        img.vmhigh > VM_BASE+LOADER-0x10000)
        stop("Need an intact Intel BootKernelExtensions.kc");
    u32 low=img.vmlow-VM_BASE, addr=ROUND((u32)(img.vmhigh-VM_BASE));
    u32 rd=addr+4*PAGE, size=0, original_end=mod[0].end;
    if (mb->count==2) {
        if (mod[1].begin<mod[0].end || mod[1].end<=mod[1].begin || mod[1].end>top)
            stop("Invalid ramdisk placement");
        size=mod[1].end-mod[1].begin;
        if (size>LOADER-rd) stop("RAM disk too large");
        original_end=mod[1].end;
    }
    boot_args *ba=(void*)addr;
    zero((void*)low,rd-low);
    if (macho_copy(&img,(void*)low)) stop("KC segment copy failed");
    if (size) x_memcpy((void*)rd,(const void*)mod[1].begin,size);
    ba->Version=kBootArgsVersion2;
    ba->Revision=kBootArgsRevision1;
    ba->efiMode=kBootArgsEfiMode64;
    ba->kaddr=low;
    ba->ksize=ROUND(rd+size)-low;
    ba->KC_hdrs_vaddr=collection(&img);
    ba->MemoryMap=addr+PAGE;
    ba->MemoryMapDescriptorSize=sizeof(EfiMemoryRange);
    ba->MemoryMapDescriptorVersion=1;
    ba->deviceTreeP=addr+2*PAGE;
    ba->efiSystemTable=addr+3*PAGE;
    ba->PhysicalMemorySize=top;
    ba->FSBFrequency=100000000;
    const char args[]="-v serial=3 cpus=1 rd=md0";
    x_memcpy(ba->CommandLine,args,sizeof(args));
    range(ba,kEfiConventionalMemory,PAGE,0x9f000);
    range(ba,kEfiLoaderData,low,low+ba->ksize);
    range(ba,kEfiConventionalMemory,low+ba->ksize,LOADER);
    range(ba,kEfiLoaderData,LOADER,ROUND(original_end));
    range(ba,kEfiConventionalMemory,ROUND(original_end),top);
    struct est *table=(void*)ba->efiSystemTable;
    acpi(table);
    tree(ba,rd,size,(const void *)(u32)table->config);
    logline("Intel KC validated / ACPI and boot arguments ready");
    logline("Handing CPU to XNU. Awaiting kernel output.");
    out(0x21,255); out(0xa1,255);
    __asm__ volatile("jmp *%1" :: "a"(addr), "r"((u32)(img.entry-VM_BASE)) : "memory");
    __builtin_unreachable();
}
