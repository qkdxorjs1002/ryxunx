// SPDX-License-Identifier: APSL-2.0
/*
 * QEMU Multiboot v1 to the public Intel XNU boot_args contract.
 * For the isolated kernel bring-up VM only. Use an intact MH_FILESET.
 * The regular Linux host must never jump through the native 32-bit reset
 * path (it assumes it owns the MMU, interrupts and physical memory).
 */
#include "handoff.h"

struct multiboot {
    u32 flags, lower_kb, upper_kb, device;
    const char *cmdline;
    u32 count;
    struct module *modules;
};
struct module { u32 begin, end, line, reserved; };
static unsigned cursor;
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
    tree(ba,rd,size,(const void *)(u32)table->config,0,NULL,NULL);
    logline("Intel KC validated / ACPI and boot arguments ready");
    logline("Handing CPU to XNU. Awaiting kernel output.");
    out(0x21,255); out(0xa1,255);
    __asm__ volatile("jmp *%1" :: "a"(addr), "r"((u32)(img.entry-VM_BASE)) : "memory");
    __builtin_unreachable();
}
