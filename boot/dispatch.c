// SPDX-License-Identifier: GPL-2.0-only
/* QEMU-only UEFI comparison. Launch the original local APFS driver, then the
 * exact staged Preboot file through UEFI. No kernel loads or firmware edits. */
#include <efi.h>
#include <efilib.h>
#include "q35_hub.h"

static void trace(const char *s, EFI_STATUS value)
{
    char line[136];
    UINTN n=0;
    while (*s && n<100) line[n++]=*s++;
    line[n++]=' ';
    for (int i=15;i>=0;--i) line[n++]="0123456789abcdef"[(value>>(i*4))&15];
    line[n++]='\r';
    line[n++]='\n';
    for (UINTN i=0;i<n;++i)
        __asm__ volatile("outb %0,%1"::"a"(line[i]),"d"((UINT16)0x3f8));
}

/* EDK's ConsoleControl was removed from some modern OVMF builds. Map its
 * two screen modes to the actual text console and GOP, keeping the exact
 * firmware mode if the platform already implements the protocol. */
typedef struct console_control console_control;
struct console_control {
    EFI_STATUS (EFIAPI *get)(console_control *,UINT32 *,BOOLEAN *,BOOLEAN *);
    EFI_STATUS (EFIAPI *set)(console_control *,UINT32);
    EFI_STATUS (EFIAPI *lock)(console_control *,CHAR16 *);
};
static EFI_GRAPHICS_OUTPUT_PROTOCOL *gop;
static UINT32 screen;
static EFI_STATUS EFIAPI get_screen(console_control *self,UINT32 *mode,BOOLEAN *graphics,BOOLEAN *locked)
{
    (void)self;
    if (mode) *mode=screen;
    if (graphics) *graphics=gop && gop->Mode && gop->Mode->Info;
    if (locked) *locked=FALSE;
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI set_screen(console_control *self,UINT32 mode)
{
    (void)self;
    if (mode>1) return EFI_UNSUPPORTED;
    if (screen==mode) return EFI_SUCCESS;
    EFI_STATUS status;
    if (mode==1) {
        if (!gop || !gop->Mode || !gop->Mode->Info) return EFI_UNSUPPORTED;
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL black={0};
        status=ST->ConOut->EnableCursor(ST->ConOut,FALSE);
        if (EFI_ERROR(status)) return status;
        status=gop->Blt(gop,&black,EfiBltVideoFill,0,0,0,0,
                        gop->Mode->Info->HorizontalResolution,
                        gop->Mode->Info->VerticalResolution,0);
        if (EFI_ERROR(status)) ST->ConOut->EnableCursor(ST->ConOut,TRUE);
    } else {
        status=ST->ConOut->ClearScreen(ST->ConOut);
        if (!EFI_ERROR(status)) status=ST->ConOut->EnableCursor(ST->ConOut,TRUE);
    }
    if (!EFI_ERROR(status)) screen=mode;
    return status;
}
static EFI_STATUS EFIAPI lock_screen(console_control *self,CHAR16 *password)
{
    (void)self;
    (void)password;
    /* The VM does not support firmware password capture or input locking. */
    return EFI_UNSUPPORTED;
}
static EFI_STATUS console(EFI_HANDLE self)
{
    EFI_GUID id={0xf42f7782,0x012e,0x4c12,{0x99,0x56,0x49,0xf9,0x43,0x04,0xf7,0x21}};
    static console_control control={get_screen,set_screen,lock_screen};
    console_control *existing=NULL;
    EFI_STATUS status=BS->LocateProtocol(&id,NULL,(void **)&existing);
    if (status!=EFI_NOT_FOUND) return status;
    status=BS->LocateProtocol(&GraphicsOutputProtocol,NULL,(void **)&gop);
    if (EFI_ERROR(status) || !ST->ConOut) return EFI_NOT_FOUND;
    return BS->InstallProtocolInterface(&self,&id,EFI_NATIVE_INTERFACE,&control);
}

static EFI_STATUS start(EFI_HANDLE self, EFI_HANDLE dev, CHAR16 *path, EFI_HANDLE *out)
{
    EFI_DEVICE_PATH *dp=FileDevicePath(dev,path);
    if (!dp) return EFI_OUT_OF_RESOURCES;
    EFI_STATUS status=BS->LoadImage(FALSE,self,dp,NULL,0,out);
    FreePool(dp);
    trace("RX original LoadImage",status);
    if (EFI_ERROR(status)) return status;
    if (StrCmp(path,L"\\apfs.efi")!=0) {
        EFI_LOADED_IMAGE *child=NULL;
        /* EFI image options are UTF-16, including their terminator. */
        static CHAR16 options[]=L"-v serial=3";
        status=BS->HandleProtocol(*out,&LoadedImageProtocol,(void **)&child);
        if (EFI_ERROR(status)) return status;
        if (child->LoadOptionsSize) return EFI_ALREADY_STARTED;
        child->LoadOptions=options;
        child->LoadOptionsSize=sizeof(options);
    }
    status=BS->StartImage(*out,NULL,NULL);
    trace("RX original StartImage returned",status);
    return status;
}

static EFI_STATUS verify(EFI_FILE_HANDLE a, EFI_FILE_HANDLE b)
{
    EFI_FILE_INFO *fa=LibFileInfo(a), *fb=LibFileInfo(b);
    UINTN size=0;
    if (fa && fb && fa->FileSize==fb->FileSize && fa->FileSize>=4096 && fa->FileSize<=4*1024*1024)
        size=fa->FileSize;
    if (fa) FreePool(fa);
    if (fb) FreePool(fb);
    if (!size) return EFI_BAD_BUFFER_SIZE;
    UINT8 x[2048], y[2048];
    while (size) {
        UINTN count=size<sizeof(x)?size:sizeof(x), n=count,m=count;
        if (EFI_ERROR(a->Read(a,&n,x)) || EFI_ERROR(b->Read(b,&m,y)) ||
            n!=count || m!=count || CompareMem(x,y,n)) return EFI_COMPROMISED_DATA;
        size-=count;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS run(EFI_HANDLE self)
{
    EFI_LOADED_IMAGE *loader;
    EFI_STATUS status=BS->HandleProtocol(self,&LoadedImageProtocol,(void **)&loader);
    if (EFI_ERROR(status)) return status;
    EFI_FILE_HANDLE esp=LibOpenRoot(loader->DeviceHandle);
    if (!esp) return EFI_NOT_FOUND;
    EFI_FILE_HANDLE f;
    status=esp->Open(esp,&f,L"msu",EFI_FILE_MODE_READ,0);
    BOOLEAN installed=status==EFI_NOT_FOUND;
    if (installed) {
        status=esp->Open(esp,&f,L"system",EFI_FILE_MODE_READ,0);
    } else if (!EFI_ERROR(status)) {
        EFI_FILE_HANDLE other;
        EFI_STATUS alternate=esp->Open(esp,&other,L"system",EFI_FILE_MODE_READ,0);
        if (alternate!=EFI_NOT_FOUND) {
            if (!EFI_ERROR(alternate)) other->Close(other);
            f->Close(f);
            return EFI_INVALID_PARAMETER;
        }
    }
    if (EFI_ERROR(status)) return status;
    CHAR8 id[37];
    UINTN len=sizeof(id);
    status=f->Read(f,&len,id);
    f->Close(f);
    if (EFI_ERROR(status) || len!=36) return EFI_INVALID_PARAMETER;
    UINT8 vmid[17];
    status=esp->Open(esp,&f,L"vmid",EFI_FILE_MODE_READ,0);
    if (EFI_ERROR(status)) return status;
    len=sizeof(vmid);
    status=f->Read(f,&len,vmid);
    f->Close(f);
    if (EFI_ERROR(status) || len!=16) return EFI_INVALID_PARAMETER;
    CHAR16 path[128]={L'\\'};
    for (UINTN i=0;i<36;++i) {
        BOOLEAN dash=i==8 || i==13 || i==18 || i==23;
        if (dash ? id[i]!='-' : !((id[i]>='0' && id[i]<='9') ||
                                  (id[i]>='A' && id[i]<='F'))) return EFI_INVALID_PARAMETER;
        path[i+1]=id[i];
    }
    StrCat(path,installed ? L"\\System\\Library\\CoreServices\\boot.efi" :
                            L"\\com.apple.installer\\boot.efi");
    trace("RX original installed selection",installed);
    EFI_HANDLE drivers[2]={NULL,NULL};
    trace("RX original APFS driver",0);
    status=start(self,loader->DeviceHandle,L"\\apfs.efi",&drivers[0]);
    if (EFI_ERROR(status)) return status;

    EFI_HANDLE *devs=NULL;
    UINTN ndev=0;
    status=BS->LocateHandleBuffer(ByProtocol,&BlockIoProtocol,NULL,&ndev,&devs);
    if (EFI_ERROR(status)) return status;
    for (UINTN i=0;i<ndev;++i) {
        EFI_BLOCK_IO *blk=NULL;
        if (EFI_ERROR(BS->HandleProtocol(devs[i],&BlockIoProtocol,(void **)&blk))) continue;
        if (!blk || !blk->Media || !blk->Media->MediaPresent ||
            !blk->Media->LogicalPartition || blk->Media->ReadOnly) continue;
        status=BS->ConnectController(devs[i],drivers,NULL,TRUE);
        trace("RX APFS partition connect",status);
    }
    FreePool(devs);
    devs=NULL;
    status=BS->LocateHandleBuffer(ByProtocol,&FileSystemProtocol,NULL,&ndev,&devs);
    if (EFI_ERROR(status)) return status;
    trace("RX filesystems",ndev);
    EFI_HANDLE selected=NULL;
    for (UINTN i=0;i<ndev;++i) {
        if (devs[i]==loader->DeviceHandle) continue;
        EFI_FILE_HANDLE root=LibOpenRoot(devs[i]), boot=NULL;
        if (!root) continue;
        status=root->Open(root,&boot,path,EFI_FILE_MODE_READ,0);
        root->Close(root);
        if (EFI_ERROR(status)) continue;
        status=esp->Open(esp,&f,L"reference",EFI_FILE_MODE_READ,0);
        if (EFI_ERROR(status)) return status;
        status=verify(boot,f);
        f->Close(f);
        boot->Close(boot);
        if (EFI_ERROR(status)) return status;
        if (selected) return EFI_ABORTED;
        selected=devs[i];
    }
    FreePool(devs);
    esp->Close(esp);
    if (!selected) return EFI_NOT_FOUND;
    EFI_HANDLE booter=NULL;
    status=console(self);
    trace("RX original console",status);
    if (EFI_ERROR(status)) return status;
    status=platform_data(self,vmid);
    trace("RX original Q35 Data Hub",status);
    if (EFI_ERROR(status)) return status;
    trace("RX original verified APFS Preboot, starting boot.efi",0);
    return start(self,selected,path,&booter);
}

EFI_STATUS efi_main(EFI_HANDLE self, EFI_SYSTEM_TABLE *st)
{
    InitializeLib(self,st);
    BS->SetWatchdogTimer(0,0,0,NULL);
    Print(L"ryxunx | Apple installer firmware comparison\r\n");
    EFI_STATUS status=run(self);
    trace("RX original stopped",status);
    Print(L"Original firmware loader returned %r. No fallback selected.\r\n",status);
    for (;;) BS->Stall(1000000);
}
