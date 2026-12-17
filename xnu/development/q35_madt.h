/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_Q35_MADT_H
#define RYXUNX_Q35_MADT_H
/* Diskless Q35 platform discovery. ACPI 6.5 section 5.2.12.
 * No AML evaluation or writes to firmware. This profile uses one
 * IOAPIC and x86 LAPIC IDs in the 8-bit range exposed by QEMU. */
#include <stdint.h>
#define RX_Q35_CPUS 64U
struct rx_acpi_cpu {
    uint32_t uid, apic;
};
struct rx_q35_info {
    uint32_t count, ioapic_id, ioapic_address, lapic_address;
    struct rx_acpi_cpu cpu[RX_Q35_CPUS];
};

static inline uint32_t rx_acpi32(const uint8_t *p)
{
    uint32_t value;
    __builtin_memcpy(&value,p,sizeof(value));
    return value;
}

static inline int rx_q35_madt(const void *bytes, uint32_t length, uint32_t boot_apic,
                              struct rx_q35_info *result)
{
    const uint8_t *p = (const uint8_t *)bytes;
    if (!p || !result || length < 44 || length > 65536 ||
        rx_acpi32(p) != 0x43495041U || rx_acpi32(p+4) != length)
        return -1;
    uint8_t checksum = 0;
    for (uint32_t i=0; i<length; ++i) checksum += p[i];
    if (checksum) return -2;
    struct rx_q35_info info = {0};
    info.lapic_address = rx_acpi32(p+36);
    unsigned int override_count = 0;
    for (uint32_t pos=44; pos<length; ) {
        if (length-pos < 2) return -3;
        const uint8_t *e = p+pos;
        uint32_t n = e[1];
        if (n < 2 || n > length-pos) return -3;
        pos += n;
        if (e[0]==1) {
            if (n!=12 || info.ioapic_address || rx_acpi32(e+8)) return -4;
            info.ioapic_id = e[2];
            info.ioapic_address = rx_acpi32(e+4);
            if (!info.ioapic_address || (info.ioapic_address&4095U)) return -4;
        } else if (e[0]==5) {
            if (n!=12 || override_count++ || rx_acpi32(e+8)) return -5;
            info.lapic_address = rx_acpi32(e+4);
        } else if (e[0]==0 || e[0]==9) {
            int x2 = e[0]==9;
            if (n != (x2 ? 16U : 8U)) return -6;
            if (!(rx_acpi32(e+(x2 ? 8 : 4))&1U)) continue;
            struct rx_acpi_cpu cpu;
            cpu.uid = x2 ? rx_acpi32(e+12) : e[2];
            cpu.apic = x2 ? rx_acpi32(e+4) : e[3];
            if (cpu.apic >= 255 || info.count >= RX_Q35_CPUS) return -7;
            for (uint32_t j=0; j<info.count; ++j)
                if (info.cpu[j].apic==cpu.apic || info.cpu[j].uid==cpu.uid) return -8;
            /* XNU retains the boot processor at slot zero. Remaining
             * processors are assigned logical slots in LAPIC order. */
            uint32_t i = info.count++;
            while (i && info.cpu[i-1].apic!=boot_apic &&
                   (cpu.apic==boot_apic || info.cpu[i-1].apic>cpu.apic)) {
                info.cpu[i]=info.cpu[i-1];
                --i;
            }
            info.cpu[i]=cpu;
        }
    }
    if (!info.count || info.cpu[0].apic!=boot_apic || !info.ioapic_address ||
        !info.lapic_address || (info.lapic_address&4095U) ||
        info.lapic_address == info.ioapic_address) return -9;
    *result = info;
    return 0;
}
#endif
