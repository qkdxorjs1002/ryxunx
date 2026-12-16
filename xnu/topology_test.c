// SPDX-License-Identifier: APSL-2.0
#include <assert.h>
#include <cpuid.h>
#include <stdio.h>
#include <string.h>
#include "ryxunx_amd.h"

int main(void)
{
    struct rx_topology t;
    const unsigned int top = 1u << 22;
    assert(rx_amd_topology(26, 0x8000001e, top, 23, 256, &t));
    assert(t.cores == 12 && t.threads == 24);
    assert(rx_amd_topology(26, 0x8000001e, top, 0, 0, &t));
    assert(t.cores == 1 && t.threads == 1);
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
    unsigned int family = (eax>>8)&15;
    if (family == 15) family += (eax>>20)&255;
    unsigned int highest = __get_cpuid_max(0x80000000, NULL);
    if (highest < 0x8000001e || family != 26) return 2;
    __cpuid(0x80000001,eax,ebx,extfeat,edx);
    __cpuid(0x80000008,eax,ebx,n,edx);
    __cpuid(0x8000001e,eax,smt,ecx,edx);
    if (!rx_amd_topology(family,highest,extfeat,n,smt,&t)) return 1;
    printf("RX CPU %s family=%u addressable_cores=%u addressable_threads=%u\n",vendor,family,t.cores,t.threads);
    return 0;
}
