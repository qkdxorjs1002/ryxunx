// SPDX-License-Identifier: APSL-2.0
/* Run in an ordinary x86-64 process. No MSR or OS configuration changes.
 * Verify the standard image produced by this CPU and the actual restore. */
#include <assert.h>
#include <cpuid.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ryxunx_amd.h"

static void fixtures(void)
{
    struct rx_xsave_components c = {
        .ymm={256,576}, .mask={64,832}, .zmm={512,896}, .hi16={1024,1408}
    };
    assert(rx_xsave_mask_offset(&c) == 832);
    c.mask[1] += 256;
    assert(!rx_xsave_mask_offset(&c));
    c.zmm[1] += 256;
    c.hi16[1] += 256;
    assert(rx_xsave_mask_offset(&c) == 1088);
    c.ymm[2] = 1;
    assert(!rx_xsave_mask_offset(&c));
    c.ymm[2] = 0;
    c.zmm[0] = 448;
    assert(!rx_xsave_mask_offset(&c));
    c.zmm[0] = 512;
    c.hi16[1] = 0xfffffff0;
    assert(!rx_xsave_mask_offset(&c));
    puts("RX PASS XSAVE layout fixtures");
}

static void component(unsigned int n, unsigned int v[4])
{
    __cpuid_count(13,n,v[0],v[1],v[2],v[3]);
}

/* XCR0 is read-only here. Restrict XSAVE/XRSTOR to the vector state
 * owned by this test process, including the low halves of its registers. */
__attribute__((target("avx512f"), noinline))
static void roundtrip(unsigned int offset)
{
    _Alignas(64) uint8_t saved[2688+64] = {0};
    _Alignas(64) uint8_t before[128], after[128] = {0};
    unsigned int marker=0xa55a, observed=0;
    for (unsigned int i=0; i<sizeof(before); i++)
        before[i] = (uint8_t)(i*37+5);
    const unsigned int length = offset + 1600;
    memset(saved+length, 0xa5, sizeof(saved)-length);
    __asm__ volatile (
        "vmovdqu64 0(%[src]), %%zmm4\n\t"
        "vmovdqu64 64(%[src]), %%zmm31\n\t"
        "kmovw %[marker], %%k7\n\t"
        "xsave64 (%[state])\n\t"
        "vpxord %%zmm4, %%zmm4, %%zmm4\n\t"
        "vpxord %%zmm31, %%zmm31, %%zmm31\n\t"
        "kxorw %%k7, %%k7, %%k7\n\t"
        "xrstor64 (%[state])\n\t"
        "kmovw %%k7, %[observed]\n\t"
        "vmovdqu64 %%zmm4, 0(%[dst])\n\t"
        "vmovdqu64 %%zmm31, 64(%[dst])\n\t"
        : [observed]"=&r"(observed)
        : [src]"r"(before), [dst]"r"(after), [state]"r"(saved),
          [marker]"r"(marker), "a"(0xe6u), "d"(0u)
        : "memory", "zmm4", "zmm31", "k7");
    assert(observed == marker && !memcmp(before, after, sizeof(before)));
    uint64_t mask;
    memcpy(&mask, saved+offset+7*8, 8);
    assert(mask == marker);
    assert(!memcmp(saved+576+4*16, before+16, 16));
    assert(!memcmp(saved+offset+64+4*32, before+32, 32));
    assert(!memcmp(saved+offset+576+15*64, before+64, 64));
    for (unsigned int i=length; i<sizeof(saved); i++) assert(saved[i] == 0xa5);
    printf("RX PASS XSAVE64/XRSTOR64 opmask=%u length=%u k7+zmm4+zmm31\n",
           offset, length);
}

int main(void)
{
    unsigned int a,b,c,d;
    struct rx_xsave_components parts;
    fixtures();
    if (__get_cpuid_max(0, NULL) < 13) goto skip;
    __cpuid(1,a,b,c,d);
    if (!(c & bit_OSXSAVE)) goto skip;
    __cpuid_count(7,0,a,b,c,d);
    if (!(b & bit_AVX512F)) goto skip;
    __asm__ volatile ("xgetbv" : "=a"(a), "=d"(d) : "c"(0));
    if ((a & 0xe6) != 0xe6) goto skip;
    component(2,parts.ymm);
    component(5,parts.mask);
    component(6,parts.zmm);
    component(7,parts.hi16);
    unsigned int offset = rx_xsave_mask_offset(&parts);
    assert(offset);
    roundtrip(offset);
    return 0;
skip:
    puts("RX SKIP AVX-512 unavailable in this environment");
    return 0;
}
