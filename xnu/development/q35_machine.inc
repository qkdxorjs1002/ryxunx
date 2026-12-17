/* SPDX-License-Identifier: APSL-2.0 */
/* Compiled into osfmk/i386/acpi.c only for the diskless diagnostic. */
#if !DEVELOPMENT || !defined(__x86_64__)
#error "The Q35 platform is restricted to the x86_64 DEVELOPMENT kernel"
#endif
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <i386/cpuid.h>
#include "q35_madt.h"

int rx_q35_discover(struct rx_q35_info *);
kern_return_t rx_q35_register(void *, uint32_t, uint32_t, processor_t *, int);
void rx_q35_ipi(uint32_t);
unsigned int rx_q35_cpu_number(void);

int
rx_q35_discover(struct rx_q35_info *inventory)
{
    unsigned int enabled = 0;
    if (!inventory || !PE_parse_boot_argn("ryxunx_diskless", &enabled, sizeof(enabled)) ||
        enabled != 1 || !(cpuid_features() & CPUID_FEATURE_VMM)) return -1;
    uint64_t root = efi_get_rsdp_physaddr();
    if (!root) return -2;
    /* XNU validates the root and table checksums on lookup. Require the
     * PCI Express configuration table as well as the CPU interrupt map. */
    ACPI_TABLE_HEADER *apic = acpi_find_table(root, "APIC");
    ACPI_TABLE_HEADER *fadt = acpi_find_table(root, "FACP");
    ACPI_TABLE_HEADER *mcfg = acpi_find_table(root, "MCFG");
    if (!apic || !fadt || !mcfg || fadt->Length < 116 || mcfg->Length < 60 ||
        (mcfg->Length-44) % 16) return -3;
    uint32_t boot = lapic_safe_apicid();
    int rc = rx_q35_madt(apic,apic->Length,boot,inventory);
    if (rc) return rc-10;
    if (inventory->count > MAX_CPUS ||
        inventory->count != acpi_count_enabled_logical_processors()) return -4;
    return 0;
}

/* The Intel machine layer performs topology sorting and actual CPU boot.
 * The second pass must follow the post-sort order, boot CPU first. */
kern_return_t
rx_q35_register(void *object, uint32_t logical, uint32_t apic, processor_t *out, int start)
{
    if (!object || !out || logical >= MAX_CPUS || apic >= MAX_LAPICIDS)
        return KERN_INVALID_ARGUMENT;
    kern_return_t result = ml_processor_register(object, apic, out, logical==0, start!=0);
    if (result==KERN_SUCCESS && start && ml_get_cpuid(apic)!=logical)
        return KERN_FAILURE;
    return result;
}

unsigned int rx_q35_cpu_number(void)
{
    return (unsigned int)get_cpu_number();
}

void rx_q35_ipi(uint32_t target)
{
    if (target < MAX_CPUS && cpu_datap((int)target) && cpu_is_running((int)target))
        cpu_interrupt((int)target);
}
