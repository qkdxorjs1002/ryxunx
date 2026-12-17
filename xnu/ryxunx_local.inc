/* SPDX-License-Identifier: APSL-2.0 */
#if DEVELOPMENT && defined(__x86_64__)
/* Included at the end of mp_desc.c. The native kernel retains its normal
 * boot path. Hosted visits are serialized. Each CPU uses its own scdatas
 * record from the measured kernel's private __DATA copy. The remaining
 * scheduler, interrupt-stack and shadow setup belongs to a later stage. */
__attribute__((used)) static const unsigned int rx_fki_cpu_geometry[4] = {
    1, sizeof(cpu_data_t), MAX_CPUS, __builtin_offsetof(cpu_data_t,cpu_this)
};

static unsigned char rx_cpu_bound[MAX_CPUS];

__attribute__((used,noinline)) static int
rx_fki_bind_cpu(unsigned int cpu, unsigned int apic, uintptr_t base)
{
    if (cpu >= MAX_CPUS || apic > 0x7fffffffU)
        return -1;
    cpu_data_t *cdp = &scdatas[cpu];
    if ((uintptr_t)cdp != base)
        return -5;
    if (!rx_cpu_bound[cpu]) {
        if ((cpu_data_ptr[cpu] && cpu_data_ptr[cpu] != cdp) ||
            (cdp->cpu_this && cdp->cpu_this != cdp) ||
            cdp->cpu_active_thread || cdp->cpu_running)
            return -2;
        for (unsigned int i = 0; i < MAX_CPUS; ++i) {
            if (rx_cpu_bound[i] && scdatas[i].cpu_phys_number == (int)apic)
                return -3;
        }
        cdp->cpu_this = cdp;
        cdp->cpu_number = (int)cpu;
        cdp->cpu_phys_number = (int)apic;
        cpu_data_ptr[cpu] = cdp;
        rx_cpu_bound[cpu] = 1;
    }
    if (current_cpu_datap() != cdp || cpu_datap((int)cpu) != cdp ||
        get_cpu_number() != (int)cpu || get_cpu_phys_number() != (int)apic)
        return -4;
    return 0;
}
#endif
