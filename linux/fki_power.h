/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_FKI_POWER_H
#define RYXUNX_FKI_POWER_H
/* A host-task API. No power_supply or ACPI types cross the FKI boundary.
 * Missing measurements are -1, not zero. The G1628-04 has one system pack. */
struct fki_power {
    int online, present, percent, charging;
    int voltage_uv;
    int design_uv;
    int charge_uah, full_uah;
    int energy_uwh, full_uwh;
    int current_ua, power_uw; /* magnitudes, direction below */
    int direction, remaining_sec, cycles;
    unsigned int resume_count;
};

struct fki_sleep_ops {
    int (*prepare)(void); /* drain I/O, sync disks and park all hosted CPUs */
    void (*resume)(void); /* includes canceled transitions */
};
int fki_power_read(struct fki_power *state);
int fki_power_bind(const struct fki_sleep_ops *client);
void fki_power_unbind(const struct fki_sleep_ops *client);
#ifdef KBUILD_MODNAME
int rx_pm_start(void);
void rx_pm_stop(void);
#endif
#endif
