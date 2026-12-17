// SPDX-License-Identifier: GPL-2.0-only
/* Intel Framework Data Hub records for the virtual Q35 board. Only the
 * installer running on this virtual machine consumes them. */
#pragma once

struct rx_record {
    UINT16 version, header;
    UINT32 bytes;
    EFI_GUID type, producer;
    UINT64 class;
    EFI_TIME time;
    UINT64 index;
};
_Static_assert(sizeof(struct rx_record)==72,"Intel Data Hub header");

typedef struct rx_hub rx_hub;
typedef struct {
    EFI_EVENT event;
    EFI_GUID type;
    BOOLEAN has_type;
    UINT64 classes, consumed;
} rx_subscriber;

struct rx_hub {
    EFI_STATUS (EFIAPI *log)(rx_hub *,EFI_GUID *,EFI_GUID *,UINT64,VOID *,UINT32);
    EFI_STATUS (EFIAPI *read)(rx_hub *,UINT64 *,EFI_EVENT *,struct rx_record **);
    EFI_STATUS (EFIAPI *subscribe)(rx_hub *,EFI_EVENT,EFI_TPL,UINT64,EFI_GUID *);
    EFI_STATUS (EFIAPI *remove)(rx_hub *,EFI_EVENT);
    UINTN count;
    struct rx_record *records[128];
    rx_subscriber subscribers[8];
};

static BOOLEAN accepts(rx_subscriber *sub,struct rx_record *entry)
{
    if (!sub) return TRUE;
    return sub->event && (!sub->classes || (sub->classes & entry->class)) &&
           (!sub->has_type || !CompareGuid(&entry->type,&sub->type));
}

static EFI_STATUS EFIAPI hub_log(rx_hub *hub,EFI_GUID *type,EFI_GUID *producer,UINT64 category,
                                VOID *data,UINT32 size)
{
    if (!hub || !type || !producer || (!data && size)) return EFI_INVALID_PARAMETER;
    if (size>65536 || hub->count>=128) return EFI_OUT_OF_RESOURCES;
    struct rx_record *entry=AllocateZeroPool(sizeof(*entry)+size);
    if (!entry) return EFI_OUT_OF_RESOURCES;
    entry->version=0x100;
    entry->header=sizeof(*entry);
    entry->bytes=sizeof(*entry)+size;
    entry->type=*type;
    entry->producer=*producer;
    entry->class=category;
    RT->GetTime(&entry->time,NULL);
    if (size) CopyMem(entry+1,data,size);
    entry->index=hub->count+1;
    hub->records[hub->count++]=entry;
    for (UINTN i=0;i<8;++i) {
        rx_subscriber *sub=&hub->subscribers[i];
        if (accepts(sub,entry)) BS->SignalEvent(sub->event);
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI hub_read(rx_hub *hub,UINT64 *index,EFI_EVENT *watch,
                                 struct rx_record **output)
{
    if (!hub || !index || !output) return EFI_INVALID_PARAMETER;
    rx_subscriber *sub=NULL;
    if (watch) {
        if (!*watch) return EFI_INVALID_PARAMETER;
        for (UINTN i=0;i<8;++i)
            if (hub->subscribers[i].event==*watch) sub=&hub->subscribers[i];
        if (!sub) return EFI_INVALID_PARAMETER;
    }
    UINT64 pos=*index ? *index-1 : sub ? sub->consumed : 0;
    while (pos<hub->count && !accepts(sub,hub->records[pos])) ++pos;
    if (pos>=hub->count) return EFI_NOT_FOUND;
    *output=hub->records[pos++];
    if (sub) sub->consumed=pos;
    while (pos<hub->count && !accepts(sub,hub->records[pos])) ++pos;
    *index=pos<hub->count ? pos+1 : 0;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI hub_subscribe(rx_hub *hub,EFI_EVENT event,EFI_TPL tpl,
                                      UINT64 categories,EFI_GUID *type)
{
    if (!hub || !event || tpl>TPL_NOTIFY) return EFI_INVALID_PARAMETER;
    rx_subscriber *available=NULL;
    for (UINTN i=0;i<8;++i) {
        if (hub->subscribers[i].event==event) return EFI_ALREADY_STARTED;
        if (!hub->subscribers[i].event) available=&hub->subscribers[i];
    }
    if (!available) return EFI_OUT_OF_RESOURCES;
    available->event=event;
    available->classes=categories;
    if (type) {
        available->has_type=TRUE;
        available->type=*type;
    }
    return BS->SignalEvent(event);
}

static EFI_STATUS EFIAPI hub_remove(rx_hub *hub,EFI_EVENT event)
{
    if (!hub || !event) return EFI_INVALID_PARAMETER;
    for (UINTN i=0;i<8;++i) {
        if (hub->subscribers[i].event!=event) continue;
        SetMem(&hub->subscribers[i],sizeof(rx_subscriber),0);
        return EFI_SUCCESS;
    }
    return EFI_NOT_FOUND;
}

static EFI_STATUS hub_entry(rx_hub *hub,EFI_GUID *family,CHAR16 *key,const VOID *value,UINTN n)
{
    EFI_GUID producer={0x64517cc8,0x6561,0x4051,{0xb0,0x3c,0x59,0x64,0xb6,0x0f,0x4c,0x7a}};
    struct {
        UINT32 version, header;
        UINT16 instance, subinstance;
        UINT32 kind, key_size, value_size;
        UINT8 content[256];
    } property={.version=0x100,.header=16,.instance=0xffff,.subinstance=0xffff};
    UINTN k=StrSize(key);
    if (k>sizeof(property.content) || n>sizeof(property.content)-k) return EFI_BAD_BUFFER_SIZE;
    property.key_size=k;
    property.value_size=n;
    CopyMem(property.content,key,k);
    for (UINTN i=0;i<n;++i) property.content[k+i]=((const UINT8 *)value)[i];
    return hub->log(hub,family,&producer,4,&property,24+k+n);
}

static EFI_STATUS platform_data(EFI_HANDLE self,UINT8 system_id[16])
{
    EFI_GUID protocol={0xae80d021,0x618e,0x11d4,{0xbc,0xd7,0,0x80,0xc7,0x3c,0x88,0x81}};
    EFI_GUID misc={0x772484b2,0x7482,0x4b91,{0x9f,0x9a,0xad,0x43,0xf8,0x1c,0x58,0x81}};
    EFI_GUID cpu={0x26fdeb7e,0xb8af,0x4ccf,{0xaa,0x97,0x02,0x63,0x3c,0xe4,0x8c,0xa7}};
    static rx_hub local={.log=hub_log,.read=hub_read,.subscribe=hub_subscribe,.remove=hub_remove};
    rx_hub *hub=NULL;
    EFI_STATUS status=BS->LocateProtocol(&protocol,NULL,(void **)&hub);
    if (status==EFI_NOT_FOUND) {
        hub=&local;
        status=BS->InstallProtocolInterface(&self,&protocol,EFI_NATIVE_INTERFACE,hub);
    }
    if (EFI_ERROR(status)) return status;
    const CHAR16 model[]=L"ryxunx,QEMU";
    const char board[]="QEMU-Q35", acpi[]="ACPI";
    status=hub_entry(hub,&misc,L"name",acpi,sizeof(acpi));
    if (!EFI_ERROR(status)) status=hub_entry(hub,&misc,L"Model",model,sizeof(model));
    if (!EFI_ERROR(status)) status=hub_entry(hub,&misc,L"board-id",board,sizeof(board));
    if (!EFI_ERROR(status)) status=hub_entry(hub,&misc,L"system-id",system_id,16);
    UINT32 a=0x40000000,b,c,d;
    __asm__ volatile("cpuid":"+a"(a),"=b"(b),"=c"(c),"=d"(d));
    if (!EFI_ERROR(status) && a>=0x40000010 && a<0x40000100) {
        a=0x40000010;
        __asm__ volatile("cpuid":"+a"(a),"=b"(b),"=c"(c),"=d"(d));
        UINT64 bus=(UINT64)b*1000;
        if (bus) status=hub_entry(hub,&cpu,L"FSBFrequency",&bus,sizeof(bus));
    }
    return status;
}
