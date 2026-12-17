// SPDX-License-Identifier: APSL-2.0
#include <assert.h>
#include <cpuid.h>
#include <stdio.h>
#include <string.h>
#include "ryxunx_amd.h"

int main(void)
{
    struct rx_topology t;
    assert(rx_long_mode_sysenter(0x756e6547, 0x49656e69, 0x6c65746e, 1u << 11));
    assert(!rx_long_mode_sysenter(0x756e6547, 0x49656e69, 0x6c65746e, 0));
    assert(!rx_long_mode_sysenter(0x68747541, 0x69746e65, 0x444d4163, 1u << 11));
    assert(!rx_long_mode_sysenter(0, 0, 0, ~0u));
    const unsigned int top = 1u << 22;
    assert(rx_amd_topology(26, 0x8000001e, top, 23, 256, &t));
    assert(t.cores == 12 && t.threads == 24);
    assert(t.thread_slots == 32 && t.core_slots == 16);
    assert(rx_amd_topology(26, 0x8000001e, top, 0x5017, 256, &t));
    assert(t.cores == 12 && t.threads == 24);
    assert(t.thread_slots == 32 && t.core_slots == 16);
    assert(t.core_slots / (32 / (t.thread_slots / t.core_slots)) == 1);
    assert(rx_amd_topology(26, 0x8000001e, top, 0x501f, 256, &t));
    assert(t.thread_slots == t.threads && t.core_slots == t.cores && t.cores == 16);
    assert(rx_amd_topology(26, 0x8000001e, top, 3, 256, &t));
    assert(t.thread_slots == 4 && t.core_slots == 2 && t.cores == 2);
    assert(rx_amd_topology(26, 0x8000001e, top, 0, 0, &t));
    assert(t.cores == 1 && t.threads == 1 && t.core_slots == 1 && t.thread_slots == 1);
    assert(!rx_amd_topology(26, 0x8000001e, top, 0x4017, 256, &t));
    assert(!rx_amd_topology(26, 0x8000001e, top, 0x5017, 512, &t));
    assert(!rx_amd_topology(26, 0x8000001e, top, 0x5017, 256, NULL));
    assert(!rx_amd_topology(26, 0x8000001e, top, 22, 256, &t));
    assert(!rx_amd_topology(26, 0x8000001e, 0, 23, 256, &t));
    assert(!rx_amd_topology(26, 0x80000008, top, 23, 256, &t));
    assert(!rx_amd_topology(6, 0x8000001e, top, 23, 256, &t));
    puts("RX PASS AMD topology fixtures");
    unsigned int eax,ebx,ecx,edx,extfeat,n,smt;
    char vendor[13]={0};
    __cpuid(0,eax,ebx,ecx,edx);
    memcpy(vendor,&ebx,4); memcpy(vendor+4,&edx,4); memcpy(vendor+8,&ecx,4);
    if (strcmp(vendor,"AuthenticAMD")) { puts("AMD hardware not present"); return 0; }
    __cpuid(1,eax,ebx,ecx,edx);
    assert(!rx_long_mode_sysenter(0x68747541,0x69746e65,0x444d4163,edx));
    printf("RX CPU AMD legacy SEP=%u long-mode SYSENTER=0\n", (edx >> 11) & 1);
    unsigned int family = (eax>>8)&15;
    if (family == 15) family += (eax>>20)&255;
    unsigned int highest = __get_cpuid_max(0x80000000, NULL);
    if (highest < 0x8000001e || family != 26) return 2;
    __cpuid(0x80000001,eax,ebx,extfeat,edx);
    __cpuid(0x80000008,eax,ebx,n,edx);
    __cpuid(0x8000001e,eax,smt,ecx,edx);
    if (!rx_amd_topology(family,highest,extfeat,n,smt,&t)) return 1;
    printf("RX CPU %s family=%u cpuid_cores=%u cpuid_threads=%u core_slots=%u thread_slots=%u\n",
           vendor, family, t.cores, t.threads, t.core_slots, t.thread_slots);
    return 0;
}
