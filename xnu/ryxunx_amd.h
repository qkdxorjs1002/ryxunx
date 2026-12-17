/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_AMD_H
#define RYXUNX_AMD_H

/* CPUID(1).EDX.SEP describes the legacy instructions on AMD. They are
 * not available in AMD long mode. Only Intel advertises a 64-bit
 * SYSENTER target. SYSCALL/SYSRET is configured separately on both. */
static inline int
rx_long_mode_sysenter(unsigned int vendor_b, unsigned int vendor_d,
                      unsigned int vendor_c, unsigned int features_d)
{
    return vendor_b == 0x756e6547U && vendor_d == 0x49656e69U &&
        vendor_c == 0x6c65746eU && (features_d & (1U << 11));
}

/* AMD family 1Ah. Read the actual topology instead of assigning an Intel
 * model number. The low byte of Fn8000_0008 ECX counts threads minus one,
 * Fn8000_001E EBX[15:8] is the SMT width minus one. The APIC ID
 * namespace can contain holes, e.g. 24 threads use a 5-bit ID. */
struct rx_topology {
    unsigned int threads;
    unsigned int cores;
    unsigned int thread_slots;
    unsigned int core_slots;
};
static inline int
rx_amd_topology(unsigned int family, unsigned int highest, unsigned int features,
                unsigned int ecx8, unsigned int ebx1e, struct rx_topology *out)
{
    if (family != 0x1a || highest < 0x8000001eU || !(features & (1u << 22)))
        return 0;
    unsigned int n = 1 + (ecx8 & 255);
    unsigned int smt = 1 + ((ebx1e >> 8) & 255);
    unsigned int width = (ecx8 >> 12) & 15;
    if (!out || smt > 2 || n % smt)
        return 0;
    /* When ApicIdCoreIdSize is zero, derive the width from NC. */
    if (!width)
        while ((1U << width) < n)
            ++width;
    unsigned int slots = 1U << width;
    if (slots < n)
        return 0;
    out->threads = n;
    out->cores = n / smt;
    out->thread_slots = slots;
    out->core_slots = slots / smt;
    return 1;
}
#endif
