/* SPDX-License-Identifier: APSL-2.0 */
#if defined(__x86_64__) && DEVELOPMENT
#include "ryxunx_hosted.h"

/*
 * Linux owns microcode, speculative-execution mitigations and LBRs on a
 * hosted CPU. Run the same decoder as the hardware boot without writing
 * any processor configuration. Do not enter the native Intel MSR paths.
 * Calls are serialized by the PE while it visits each FKI thread.
 */
__attribute__((used, noinline)) static int
rx_fki_cpu_init(struct rx_xnu_machine *out)
{
    uint32_t regs[4], package[4];
    uint32_t count = 0;
    if (!out || out->version != RX_MACHINE_VERSION || out->size != sizeof(*out) ||
        !PE_parse_boot_argn("ryxunx_cpus", &count, sizeof(count)) || !count) {
        return -1;
    }
    cpuid_fn(0, regs);
    if (regs[ebx] != 0x68747541 || regs[edx] != 0x69746e65 ||
        regs[ecx] != 0x444d4163 || regs[eax] < 0x0d) {
        return -2;
    }
    cpuid_fn(1, regs);
    out->signature = regs[eax];
    if (((regs[eax] >> 8) & 15) != 15 || ((regs[eax] >> 20) & 255) != 11) {
        return -3;
    }
    cpuid_fn(0x80000000, regs);
    if (regs[eax] < 0x8000001e) {
        return -4;
    }
    cpuid_fn(0x80000007, regs);
    if (!(regs[edx] & (uint32_t)CPUID_EXTFEATURE_TSCI)) {
        return -5;
    }
    cpuid_fn(0x8000001e, package);
    out->apic = package[eax];
    if (cpuid_cpu_infop == NULL) {
        rx_describe_boot_cpu();
        cpuid_cpu_infop = &cpuid_cpu_info;
    }
    const i386_cpu_info_t *info = cpuid_info();
    if (!rx_is_amd(info) || info->cpuid_signature != out->signature ||
        info->cpuid_family != 0x1a || count > info->thread_count ||
        !info->cache_linesize) {
        return -6;
    }
    out->family = cpuid_family();
    out->subtype = info->cpuid_cpu_subtype;
    out->threads = info->thread_count;
    out->cores = info->core_count;
    out->thread_slots = info->cpuid_logical_per_package;
    out->core_slots = info->cpuid_cores_per_package;
    out->cache_line = info->cache_linesize;
    out->mask_offset = 0;
    if (info->cpuid_leaf7_features & CPUID_LEAF7_FEATURE_AVX512F) {
        struct rx_xsave_components x;
        if (!info->cpuid_xsave_leafp) {
            return -7;
        }
        const cpuid_xsave_leaf_t *leaf = info->cpuid_xsave_leafp;
        for (unsigned int i = 0; i < 4; ++i) {
            x.ymm[i] = leaf[2].extended_state[i];
            x.mask[i] = leaf[5].extended_state[i];
            x.zmm[i] = leaf[6].extended_state[i];
            x.hi16[i] = leaf[7].extended_state[i];
        }
        out->mask_offset = rx_xsave_mask_offset(&x);
        if (!out->mask_offset) {
            return -8;
        }
    }
    return 0;
}
#endif
