// SPDX-License-Identifier: APSL-2.0
/*
 * Intel XNU kernel bring-up under QEMU + OVMF, outside the Linux host.
 * No disk writes, provisioning, kernel edits or persistent firmware state.
 * This program is a VM experiment. Do not install it on a physical ESP.
 */
#include <efi.h>
#include <efilib.h>
#include "handoff.h"

#define MAP_BYTES (32 * PAGE)
#define RT_WINDOW (8 * 1024 * 1024u)
_Static_assert(sizeof(boot_args) <= PAGE, "boot arguments page");
_Static_assert(sizeof(EFI_MEMORY_DESCRIPTOR)==sizeof(EfiMemoryRange), "EFI ABI");
struct transfer { u32 args, entry, source, destination, words; };
extern __attribute__((noreturn)) void enter_legacy(const struct transfer *state);

/* The public kernel test uses a different EFI image without a root disk.
 * The recovery loader continues to require an actual kernel collection. */
#ifdef RX_DIAGNOSTIC_KERNEL
#define RX_STANDALONE 1
#else
#define RX_STANDALONE 0
#endif
#if defined(RX_DIAGNOSTIC_KERNEL) || defined(RX_DIAGNOSTIC_FILESET)
#define RX_DISKLESS 1
#else
#define RX_DISKLESS 0
#endif

static void serial(const char *s) {
    while (*s) {
        while (!(in(0x3fd) & 0x20)) {}
        out(0x3f8, *s++);
    }
}
static void hex(u64 value) {
    char buf[17];
    for (unsigned i=0; i<16; ++i)
        buf[i]="0123456789abcdef"[value>>((15-i)*4)&15];
    buf[16]=0;
    serial(buf);
}
static __attribute__((noreturn)) void stop(const char *s) {
    serial("ryxunx EFI error: "); serial(s); serial("\r\n");
    for (;;) __asm__ volatile("cli; hlt");
}
static void check(EFI_STATUS status, const char *s) {
    if (EFI_ERROR(status)) {
        serial("EFI status "); hex(status); serial("\r\n");
        stop(s);
    }
}
/* OVMF's VirtioRngDxe offers EFI_RNG_ALGORITHM_RAW. Request the Intel
 * booter's full 64 bytes before ExitBootServices and erase local copies.
 * Only the separate diskless lab is configured with this device. */
static void development_seed(u8 *dst) {
    EFI_GUID protocol = EFI_RNG_PROTOCOL_GUID;
    EFI_RNG_ALGORITHM raw = EFI_RNG_ALGORITHM_RAW;
    EFI_HANDLE *handles = NULL;
    UINTN n = 0;
    check(BS->LocateHandleBuffer(ByProtocol,&protocol,NULL,&n,&handles),"Locate EFI RNG");
    for (UINTN i=0; i<n; i++) {
        EFI_RNG_PROTOCOL *rng = NULL;
        if (EFI_ERROR(BS->HandleProtocol(handles[i],&protocol,(void **)&rng))) continue;
        if (EFI_ERROR(rng->GetRNG(rng,&raw,64,dst))) continue;
        FreePool(handles);
        serial("RX EFI RNG raw seed available\r\n");
        return;
    }
    stop("No EFI raw entropy source");
}
static EFI_FILE_HANDLE open_asset(EFI_FILE_HANDLE dir, CHAR16 *name, u32 maximum, u32 *size) {
    EFI_FILE_HANDLE f;
    check(dir->Open(dir,&f,name,EFI_FILE_MODE_READ,0),"File open");
    EFI_FILE_INFO *info=LibFileInfo(f);
    if (!info || !info->FileSize || info->FileSize>maximum) stop("Invalid asset length");
    *size=info->FileSize;
    FreePool(info);
    return f;
}
static void read_asset(EFI_FILE_HANDLE f, void *p, UINTN length) {
    while (length) {
        UINTN chunk=length>0x400000 ? 0x400000 : length;
        check(f->Read(f,&chunk,p),"File read");
        if (!chunk || chunk>length) stop("Short asset");
        p=(u8*)p+chunk;
        length-=chunk;
    }
    check(f->Close(f),"File close");
}
static void gop_video(Boot_Video *video) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop;
    check(BS->LocateProtocol(&GraphicsOutputProtocol,NULL,(void **)&gop),"Missing GOP");
    for (u32 i=0; i<gop->Mode->MaxMode; ++i) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info;
        UINTN bytes;
        if (EFI_ERROR(gop->QueryMode(gop,i,&bytes,&info))) continue;
        int panel=info->HorizontalResolution==2560 && info->VerticalResolution==1600 &&
                  info->PixelFormat==PixelBlueGreenRedReserved8BitPerColor;
        FreePool(info);
        if (panel && !EFI_ERROR(gop->SetMode(gop,i))) break;
    }
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *m=gop->Mode->Info;
    if (m->PixelFormat!=PixelBlueGreenRedReserved8BitPerColor ||
        m->HorizontalResolution>m->PixelsPerScanLine ||
        (u64)m->PixelsPerScanLine*m->VerticalResolution*4>gop->Mode->FrameBufferSize)
        stop("Unsupported GOP framebuffer");
    video->v_display=FB_TEXT_MODE;
    video->v_baseAddr=gop->Mode->FrameBufferBase;
    video->v_width=m->HorizontalResolution;
    video->v_height=m->VerticalResolution;
    video->v_rowBytes=m->PixelsPerScanLine*4;
    video->v_depth=32;
    Print(L"ryxunx  |  Intel XNU / OVMF  |  %dx%d\r\n",video->v_width,video->v_height);
    serial("GOP width "); hex(video->v_width); serial(" height "); hex(video->v_height); serial("\r\n");
}
static void get_firmware(EFI_SYSTEM_TABLE *st, struct acpi_table *cfg, struct firmware_info *fw) {
    EFI_GUID acpi=ACPI_20_TABLE_GUID, smbios=SMBIOS_TABLE_GUID, smbios3=SMBIOS3_TABLE_GUID;
    fw->revision=st->FirmwareRevision;
    UINTN size=StrSize(st->FirmwareVendor);
    if (!size || size>sizeof(fw->vendor)) stop("Firmware name length");
    x_memcpy(fw->vendor,st->FirmwareVendor,size);
    fw->vendor_length=size;
    for (UINTN i=0;i<st->NumberOfTableEntries;i++) {
        EFI_CONFIGURATION_TABLE *item=&st->ConfigurationTable[i];
        struct acpi_table *to;
        if (!item->VendorTable) continue;
        if (!CompareGuid(&acpi,&item->VendorGuid)) to=cfg;
        else if (!CompareGuid(&smbios,&item->VendorGuid)) to=&fw->smbios;
        else if (!CompareGuid(&smbios3,&item->VendorGuid)) to=&fw->smbios3;
        else continue;
        x_memcpy(to->guid,&item->VendorGuid,sizeof(to->guid));
        to->ptr=(u64)item->VendorTable;
    }
    if (!cfg->ptr) stop("ACPI 2.0 configuration table missing");
    serial(fw->smbios.ptr || fw->smbios3.ptr ? "SMBIOS present\r\n" : "No SMBIOS\r\n");
}
/* The 0x40000010 virtual clock leaf reports TSC and bus in kHz. */
static void get_clocks(struct firmware_info *fw, boot_args *ba) {
    u32 a=0x40000000,b,c,d;
    ba->FSBFrequency=100000000;
    __asm__ volatile("cpuid":"+a"(a),"=b"(b),"=c"(c),"=d"(d));
    if (a<0x40000010 || a>=0x40000100) return;
    a=0x40000010;
    __asm__ volatile("cpuid":"+a"(a),"=b"(b),"=c"(c),"=d"(d));
    if (a>=100000 && a<=10000000) fw->tsc_hz=1000ULL*a;
    if (b>=1000 && b<=a) ba->FSBFrequency=1000ULL*b;
}
static void reserve(u32 start, u32 end) {
    EFI_PHYSICAL_ADDRESS pa=start;
    EFI_STATUS result=BS->AllocatePages(AllocateAddress,EfiLoaderData,(end-start)/PAGE,&pa);
    if (EFI_ERROR(result)) {
        static u8 map[MAP_BYTES] __attribute__((aligned(8)));
        UINTN used=sizeof(map), stride, key;
        u32 ver;
        check(BS->GetMemoryMap(&used,(void *)map,&key,&stride,&ver),"Memory map");
        for (UINTN off=0;off<used;off+=stride) {
            EFI_MEMORY_DESCRIPTOR *r=(void *)(map+off);
            if (r->PhysicalStart>=end || r->PhysicalStart+r->NumberOfPages*PAGE<=start) continue;
            serial("Range "); hex(r->PhysicalStart); serial(" length "); hex(r->NumberOfPages*PAGE);
            serial(" type "); hex(r->Type); serial("\r\n");
        }
        check(result,"Cannot claim unslid kernel region");
    }
}
/* Reserve virtual addresses inside the boot allocation. XNU maps each
 * EFI_MEMORY_RUNTIME descriptor to its actual firmware-owned backing.
 * Also retain a low read-only snapshot for the early physmap lookup of
 * EFI configuration tables before the runtime mappings are available. */
static void runtime(EFI_HANDLE handle, EFI_SYSTEM_TABLE *st, boot_args *ba, u32 window) {
    u8 *map=(void *)(uintptr_t)ba->MemoryMap;
    UINTN used, stride, key;
    u32 ver;
    EFI_STATUS status=EFI_INVALID_PARAMETER;
    EFI_RUNTIME_SERVICES *rt=st->RuntimeServices;
    for (int attempt=0; attempt<3 && status==EFI_INVALID_PARAMETER; ++attempt) {
        used=MAP_BYTES;
        check(BS->GetMemoryMap(&used,(void *)map,&key,&stride,&ver),"GetMemoryMap");
        if (stride<sizeof(EfiMemoryRange) || stride>MAP_BYTES || used%stride) stop("EFI descriptor stride");
        u64 total=0, cursor=window, validated=0;
        for (UINTN off=0; off<used; off+=stride) {
            EFI_MEMORY_DESCRIPTOR *r=(void *)(map+off);
            u64 bytes=r->NumberOfPages*PAGE;
            /* _pstart is linked at low physical memory. OVMF may own
             * part of it until ExitBootServices, including page tables.
             * Reclaim only conventional and retired boot-service pages. */
            u64 lo=r->PhysicalStart, hi=lo+bytes;
            if (lo< (u64)ba && hi>ba->kaddr) {
                if ((r->Attribute&EFI_MEMORY_RUNTIME) ||
                    (r->Type!=EfiConventionalMemory && r->Type!=EfiBootServicesData &&
                     r->Type!=EfiBootServicesCode)) stop("KC overlaps protected firmware memory");
                if (lo<ba->kaddr) lo=ba->kaddr;
                if (hi>(u64)ba) hi=(u64)ba;
                validated+=hi-lo;
            }
            if (r->Type>=EfiLoaderCode && r->Type<=EfiACPIMemoryNVS && r->Type!=EfiUnusableMemory)
                total+=bytes;
            if (!(r->Attribute&EFI_MEMORY_RUNTIME)) continue;
            if (bytes>window+RT_WINDOW-cursor) stop("Runtime mapping exceeds reserved space");
            r->VirtualStart=VM_BASE+cursor;
            cursor+=bytes;
        }
        if (validated!=(u64)ba-ba->kaddr) stop("Incomplete KC memory map");
        ba->MemoryMapSize=used;
        ba->MemoryMapDescriptorSize=stride;
        ba->MemoryMapDescriptorVersion=ver;
        ba->PhysicalMemorySize=total;
        status=BS->ExitBootServices(handle,key);
    }
    check(status,"ExitBootServices");
    check(rt->SetVirtualAddressMap(used,stride,ver,(void *)map),"SetVirtualAddressMap");
    for (UINTN off=0;off<used;off+=stride) {
        const EFI_MEMORY_DESCRIPTOR *r=(void *)(map+off);
        if ((r->Attribute&EFI_MEMORY_RUNTIME) && r->Type==EfiRuntimeServicesData)
            x_memcpy((void *)(r->VirtualStart-VM_BASE),(void *)r->PhysicalStart,r->NumberOfPages*PAGE);
    }
    x_memcpy((void *)(uintptr_t)ba->efiSystemTable,st,sizeof(*st));
    serial("OVMF virtual runtime "); hex((u64)st->RuntimeServices); serial("\r\n");
}
EFI_STATUS efi_main(EFI_HANDLE handle, EFI_SYSTEM_TABLE *st) {
    InitializeLib(handle,st);
    out(0x3f9,0); out(0x3fb,3);
    serial("ryxunx EFI start\r\n");
    EFI_LOADED_IMAGE *self;
    check(BS->HandleProtocol(handle,&LoadedImageProtocol,(void **)&self),"Loaded image");
    if ((u64)self->ImageBase+self->ImageSize>UINT32_MAX) stop("Loader address above 4 GiB");
    EFI_FILE_HANDLE dir=LibOpenRoot(self->DeviceHandle);
    if (!dir) stop("EFI system partition");
    check(BS->SetWatchdogTimer(0,0,0,NULL),"Watchdog");
    struct acpi_table acpi={};
    struct firmware_info fw={};
    get_firmware(st,&acpi,&fw);
    u8 boot_seed[64];
    if (RX_DISKLESS) {
        development_seed(boot_seed);
        fw.boot_seed=boot_seed;
    }
    Boot_Video video={};
    gop_video(&video);
    u32 kcsize, rdsize=0, idsize;
    u8 system_id[16];
    EFI_FILE_HANDLE id=open_asset(dir,L"vmid",16,&idsize);
    if (idsize!=sizeof(system_id)) stop("Invalid VM UUID");
    read_asset(id,system_id,idsize);
    EFI_FILE_HANDLE kc=open_asset(dir,L"kernel",128u<<20,&kcsize);
    EFI_FILE_HANDLE disk=NULL, volume;
    char uuid[37]={};
    EFI_STATUS mode=dir->Open(dir,&volume,L"volume",EFI_FILE_MODE_READ,0);
    if (RX_DISKLESS) {
        if (mode!=EFI_NOT_FOUND) stop("Unexpected standalone volume");
    } else if (mode==EFI_NOT_FOUND) {
        disk=open_asset(dir,L"ramdisk",384u<<20,&rdsize);
    } else {
        check(mode,"Boot volume");
        EFI_FILE_INFO *vinfo=LibFileInfo(volume);
        if (!vinfo || vinfo->FileSize!=36) stop("Invalid volume ID length");
        FreePool(vinfo);
        read_asset(volume,uuid,36);
        for (unsigned i=0; i<36; ++i) {
            int sep=i==8 || i==13 || i==18 || i==23;
            if (sep ? uuid[i]!='-' : !((uuid[i]>='0' && uuid[i]<='9') ||
                                      (uuid[i]>='A' && uuid[i]<='F'))) stop("Invalid volume ID");
        }
    }
    EFI_PHYSICAL_ADDRESS file=UINT32_MAX;
    check(BS->AllocatePages(AllocateMaxAddress,EfiLoaderData,ROUND(kcsize)/PAGE,&file),"KC buffer");
    Print(RX_STANDALONE ? L"Reading public XNU test kernel...\r\n" :
                          L"Reading Intel kernel collection...\r\n");
    read_asset(kc,(void*)file,kcsize);
    struct xnu_image img;
    if (macho_load(&img,(const void*)file,kcsize,~0UL) ||
        img.filetype!=(RX_STANDALONE ? 2 : MH_FILESET) || img.vmlow<VM_BASE+0x100000 ||
        img.vmhigh>VM_BASE+(256u<<20)) stop("Invalid Intel KC");
    if (RX_DISKLESS && img.entry!=macho_sym(&img,"__start") &&
        img.entry!=macho_sym(&img,"_pstart")) stop("Unexpected standalone entry");
    u32 low=img.vmlow-VM_BASE, addr=ROUND((u32)(img.vmhigh-VM_BASE));
    u32 rd=addr+3*PAGE+MAP_BYTES, window=rd+ROUND(rdsize), end=window+RT_WINDOW;
    reserve(addr,end);
    EFI_PHYSICAL_ADDRESS staging=UINT32_MAX;
    check(BS->AllocatePages(AllocateMaxAddress,EfiLoaderData,(addr-low)/PAGE,&staging),"KC staging");
    struct transfer state={addr,img.entry-VM_BASE,staging,low,(addr-low)/4};
    if ((u64)(&state+1)>UINT32_MAX) stop("Firmware stack above 4 GiB");
    boot_args *ba=(void *)(uintptr_t)addr;
    zero(ba,rd-addr);
    zero((void *)staging,addr-low);
    if (macho_copy(&img,(void *)staging)) stop("KC placement");
    if (disk) {
        Print(L"Loading local RAM disk...\r\n");
        read_asset(disk,(void *)(uintptr_t)rd,rdsize);
    }
    check(dir->Close(dir),"Close root");
    ba->Version=kBootArgsVersion2;
    ba->Revision=kBootArgsRevision1;
    ba->efiMode=kBootArgsEfiMode64;
    ba->kaddr=low;
    ba->ksize=end-low;
    /* XNU's i386 vstart handles unslid MH_EXECUTE without a fileset. */
    ba->KC_hdrs_vaddr=RX_STANDALONE ? 0 : collection(&img);
    ba->Video=video;
    ba->deviceTreeP=addr+PAGE;
    ba->efiSystemTable=addr+2*PAGE;
    ba->MemoryMap=addr+3*PAGE;
    get_clocks(&fw,ba);
    if (RX_DISKLESS) {
        const char args[]="-v serial=3 ryxunx_diskless=1";
        x_memcpy(ba->CommandLine,args,sizeof(args));
        serial(RX_STANDALONE ? "RX development kernel: no KC or root disk\r\n" :
                               "RX development kernel: single kernel fileset, no root disk\r\n");
    } else if (disk) {
        const char args[]="-v serial=3 cpus=1 rd=md0";
        x_memcpy(ba->CommandLine,args,sizeof(args));
    } else {
        const char args[]="-v serial=3 rd=uuid boot-uuid=";
        x_memcpy(ba->CommandLine,args,sizeof(args)-1);
        x_memcpy(ba->CommandLine+sizeof(args)-1,uuid,sizeof(uuid));
    }
    check(BS->FreePages(file,ROUND(kcsize)/PAGE),"Free KC source");
    Print(L"Ready to enter XNU. Kernel diagnostics on COM1.\r\n");
    runtime(handle,st,ba,window);
    tree(ba,rd,rdsize,&acpi,(u64)st->RuntimeServices,system_id,&fw);
    if (RX_DISKLESS)
        for (unsigned i=0; i<sizeof(boot_seed); i++) ((volatile u8 *)boot_seed)[i]=0;
    serial("Handing CPU to XNU. Awaiting kernel output.\r\n");
    out(0x21,255); out(0xa1,255);
    enter_legacy(&state);
}
