// SPDX-License-Identifier: APSL-2.0
/* Freestanding, no Linux calls or symbols. XNU's SecureDT implementation
 * consumes the tree via the FKI mailbox. This is the early platform stage
 * of the port, not XNU's VM, scheduler or BSD initialization. */
#include "abi.h"
#include "device_tree.h"
#include "fki_boot.h"
#include "rx_battery_convert.h"
#include "io.h"
#include "../ryxunx_amd.h"
#include <cpuid.h>
#include "rx_linked.h"
#if RX_LINKED
#include "linked.h"
#endif
#if RX_HAS_CONSOLE
#include "console.h"
#endif

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; --n, ++a, ++b) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *p=a, *q=b;
    for (size_t i=0;i<n;++i) if (p[i]!=q[i]) return p[i]-q[i];
    return 0;
}
size_t strlen(const char *s) {
    const char *p=s;
    while (*p) ++p;
    return p-s;
}

static int read_value(const char *path, const char *key, unsigned long long *out) {
    DTEntry entry;
    const void *bytes;
    unsigned int length;
    if (SecureDTLookupEntry(NULL,path,&entry)!=kSuccess ||
        SecureDTGetProperty(entry,key,&bytes,&length)!=kSuccess ||
        length!=sizeof(*out)) return -1;
    __builtin_memcpy(out,bytes,sizeof(*out));
    return 0;
}

static int topology(struct rx_boot_record *r) {
    unsigned int eax,ebx,ecx,edx;
    __cpuid(0,eax,ebx,ecx,edx);
    r->amd = ebx == 0x68747541u && edx == 0x69746e65u && ecx == 0x444d4163u;
    __cpuid(1,eax,ebx,ecx,edx);
    r->apic = ebx >> 24;
    r->family = (eax >> 8) & 15;
    if (r->family == 15) r->family += (eax >> 20) & 255;
    r->addressable_threads = r->addressable_cores = 0;
    if (r->amd && r->family == 0x1a) {
        unsigned int features, topology8, topology1e;
        unsigned int highest = __get_cpuid_max(0x80000000, NULL);
        struct rx_topology info;
        if (highest < 0x8000001e) return -1;
        __cpuid(0x80000001, eax, ebx, features, edx);
        __cpuid(0x80000008, eax, ebx, topology8, edx);
        __cpuid(0x8000001e, eax, topology1e, ecx, edx);
        if (!rx_amd_topology(r->family,highest,features,topology8,topology1e,&info))
            return -1;
        r->addressable_threads = info.threads;
        r->addressable_cores = info.cores;
        r->apic = eax;
    }
    return 0;
}

static uint32_t le32(const uint8_t *p) {
    uint32_t v;
    __builtin_memcpy(&v,p,sizeof(v));
    return v;
}

static uint64_t le64(const uint8_t *p) {
    uint64_t v;
    __builtin_memcpy(&v,p,sizeof(v));
    return v;
}

/* A retained copy in the PE's private RW/NX data page. The host cannot
 * resume a newly initialized platform by merely updating the mailbox. */
static struct {
    uint64_t session, ticks, frequency, disk_size, wakes;
    uint32_t header_crc, epoch, phase;
} saved;

static int power_valid(const struct rx_boot_record *r) {
    return r->ticks && r->frequency && r->power.percent >= -1 &&
        r->power.percent <= 100 && r->power.present >= -1 &&
        r->power.present <= 1 && r->power.online >= -1 && r->power.online <= 1 &&
        r->power.charging >= -1 && r->power.charging <= 1;
}

static int publish_battery(struct rx_boot_record *r) {
    struct rx_battery p=rx_convert_battery(&r->power);
    if (!rx_battery_valid(&p)) return 80;
#if RX_HAS_BATTERY
    typedef int (*update_t)(const struct rx_battery *);
    typedef int (*read_t)(struct rx_battery *,unsigned int);
    if (RX_FN(rx_fki_battery_publish,update_t)(&p)) return 81;
    if (RX_FN(ryxunx_power_read,read_t)(&r->battery,sizeof(p)) ||
        memcmp(&r->battery,&p,sizeof(p))) return 82;
#else
    r->battery=p;
#endif
    return 0;
}

static int restore_state(struct rx_boot_record *r) {
    unsigned long long tsc;
#if RX_LINKED
    if (linked_platform(r, 0)) return 25;
#if RX_HAS_MACHINE
    if (topology(r) || linked_machine(r)) return 44;
#endif
#endif
    if (!saved.session || saved.session != r->session ||
        saved.wakes != r->wake_count || r->ticks < saved.ticks ||
        r->frequency != saved.frequency || !power_valid(r) ||
        read_value("/efi/platform", "TSCFrequency", &tsc) ||
        !tsc || tsc != r->observed_tsc) return 9;
    if (r->request == RX_REQUEST_PARK) {
        if (saved.phase != RX_REQUEST_FINISHED ||
            r->power.resume_count != saved.epoch) return 10;
        saved.ticks = r->ticks;
        saved.phase = r->request = RX_REQUEST_PARKED;
    } else {
        if (saved.phase != RX_REQUEST_PARKED ||
            r->power.resume_count != saved.epoch + 1u) return 11;
        saved.phase = r->request = RX_REQUEST_CHECK_DISK;
    }
    return 0;
}

/* Validate the primary GPT header provided by the Linux-owned block
 * device. Do not interpret a successful read as a mountable root. */
static int probe_disk(struct rx_boot_record *r) {
    const uint8_t *p = r->sector;
    uint32_t crc = ~0u, size = le32(p+12);
    if (r->disk_size < 68*512 || (r->disk_size & 511) || size < 92 ||
        size > sizeof(r->sector) || memcmp(p,"EFI PART",8) || le32(p+8) != 65536 ||
        le64(p+24) != 1 || le64(p+32) != (r->disk_size >> 9)-1 ||
        le64(p+40) < 34 || le64(p+40) > le64(p+48) ||
        le64(p+48) >= le64(p+32)) return 5;
    for (uint32_t i=0;i<size;i++) {
        if (i < 16 || i >= 20) crc ^= p[i];
        for (int bit=0;bit<8;bit++) crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
    }
    if (~crc != le32(p+16)) return 6;
    if (r->request == RX_REQUEST_CHECK_DISK) {
        if (saved.phase != RX_REQUEST_CHECK_DISK || r->session != saved.session ||
            saved.disk_size != r->disk_size || saved.header_crc != ~crc ||
            r->power.resume_count != saved.epoch + 1u || !power_valid(r) ||
            r->ticks < saved.ticks || r->wake_count != saved.wakes ||
            r->frequency != saved.frequency) return 12;
        r->wake_count = ++saved.wakes;
    } else {
        if (saved.phase != RX_REQUEST_GPT || !r->session || r->wake_count ||
            !power_valid(r)) return 13;
        saved.session = r->session;
        saved.wakes = 0;
        saved.frequency = r->frequency;
        saved.disk_size = r->disk_size;
        saved.header_crc = ~crc;
    }
    saved.epoch = r->power.resume_count;
    saved.ticks = r->ticks;
    saved.phase = RX_REQUEST_FINISHED;
    int battery_status = publish_battery(r);
    if (battery_status) return battery_status;
#if RX_HAS_CONSOLE
    if (r->draw_console && display_platform(r)) return 26;
#endif
    r->last_usable = le64(p+48);
    r->request = RX_REQUEST_FINISHED;
    return 0;
}

__attribute__((section(".text.entry")))
int rx_platform_start(struct rx_boot_record *r, struct rx_io *io) {
    if (!r || r->version!=RX_BOOT_VERSION || !r->length ||
        r->length>sizeof(r->tree)) return 1;
    if (r->request == RX_REQUEST_PARK || r->request == RX_REQUEST_WAKE)
        return restore_state(r);
    if (r->request == RX_REQUEST_BATTERY) {
        if (saved.phase != RX_REQUEST_FINISHED || !saved.session ||
            r->session != saved.session || r->wake_count != saved.wakes ||
            r->power.resume_count != saved.epoch || r->ticks < saved.ticks ||
            r->frequency != saved.frequency || !power_valid(r)) return 83;
        int rc = publish_battery(r);
        if (rc) return rc;
        saved.ticks = r->ticks;
        r->request = RX_REQUEST_FINISHED;
        return 0;
    }
#if RX_HAS_IO
    if (r->request == RX_REQUEST_DEVICES || r->request == RX_REQUEST_FRAME ||
        (RX_HAS_THREADS && r->request == RX_REQUEST_THREAD_NMI) ||
        (RX_HAS_CHANNEL && r->request == RX_REQUEST_CHANNEL) ||
        (RX_HAS_HOSTCALL && (r->request == RX_REQUEST_DRM || r->request == RX_REQUEST_SUBMIT))) {
        if (saved.phase != RX_REQUEST_FINISHED || r->session != saved.session ||
            r->wake_count != saved.wakes) return 65;
        int rc = rx_io_step(r,io);
        if (!rc && io->state == RX_IO_COMPLETE) r->request = RX_REQUEST_FINISHED;
        return rc;
    }
#endif
    if (r->request == RX_REQUEST_POWER) {
        if (saved.phase != RX_REQUEST_POWER || !power_valid(r)) return 7;
        saved.phase = r->request = RX_REQUEST_GPT;
        return 0;
    }
    if (r->request == RX_REQUEST_GPT || r->request == RX_REQUEST_CHECK_DISK) {
        int rc = rx_io_step(r,io);
        if (rc || io->state != RX_IO_COMPLETE) return rc;
        return probe_disk(r);
    }
    if (r->request != RX_REQUEST_BEGIN || saved.phase == RX_REQUEST_PARKED ||
        saved.phase == RX_REQUEST_CHECK_DISK) return 8;
    saved.session = 0;
    saved.phase = RX_REQUEST_BEGIN;
#if RX_LINKED
    static unsigned int initialized;
    int status = linked_platform(r, !initialized);
    if (status) return status;
    initialized = 1;
#else
    SecureDTInit(r->tree,r->length);
#endif
    if (read_value("/chosen/ryxunx","fki-version",&r->observed_abi) ||
        read_value("/chosen/ryxunx","logical-cpus",&r->observed_cpus) ||
        read_value("/chosen/ryxunx","image-bytes",&r->observed_image) ||
        read_value("/efi/platform","TSCFrequency",&r->observed_tsc)) return 2;
    if (!r->observed_tsc || !r->observed_cpus ||
        r->expected_cpus!=r->observed_cpus || r->expected_abi!=r->observed_abi ||
        r->expected_tsc!=r->observed_tsc || r->expected_image!=r->observed_image)
        return 3;
    if (topology(r)) return 4;
#if RX_HAS_MACHINE
    status = linked_machine(r);
    if (status) return status;
#endif
    saved.phase = r->request = RX_REQUEST_POWER;
    return 0;
}
