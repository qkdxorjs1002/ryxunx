// SPDX-License-Identifier: APSL-2.0
/* Freestanding, no Linux calls or symbols. XNU's SecureDT implementation
 * consumes the tree via the FKI mailbox. This is the early platform stage
 * of the port, not XNU's VM, scheduler or BSD initialization. */
#include "abi.h"
#include "device_tree.h"
#include "fki_boot.h"
#include "../ryxunx_amd.h"
#include <cpuid.h>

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
    r->last_usable = le64(p+48);
    r->request = RX_REQUEST_FINISHED;
    return 0;
}

__attribute__((section(".text.entry")))
int rx_platform_start(struct rx_boot_record *r) {
    if (!r || r->version!=RX_BOOT_VERSION || !r->length ||
        r->length>sizeof(r->tree)) return 1;
    if (r->request == RX_REQUEST_POWER) {
        if (!r->ticks || !r->frequency || r->power.percent < -1 ||
            r->power.percent > 100 || r->power.present < -1 ||
            r->power.present > 1) return 7;
        r->request = RX_REQUEST_GPT;
        return 0;
    }
    if (r->request == RX_REQUEST_GPT) return probe_disk(r);
    if (r->request != RX_REQUEST_BEGIN) return 8;
    SecureDTInit(r->tree,r->length);
    if (read_value("/chosen/ryxunx","fki-version",&r->observed_abi) ||
        read_value("/chosen/ryxunx","logical-cpus",&r->observed_cpus) ||
        read_value("/chosen/ryxunx","image-bytes",&r->observed_image) ||
        read_value("/efi/platform","TSCFrequency",&r->observed_tsc)) return 2;
    if (!r->observed_tsc || !r->observed_cpus ||
        r->expected_cpus!=r->observed_cpus || r->expected_abi!=r->observed_abi ||
        r->expected_tsc!=r->observed_tsc || r->expected_image!=r->observed_image)
        return 3;
    if (topology(r)) return 4;
    r->request = RX_REQUEST_POWER;
    return 0;
}
