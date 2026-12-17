/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_BATTERY_ABI_H
#define RYXUNX_BATTERY_ABI_H
/* Fixed-width x86_64 host/guest record. Capacities are either both in
 * mAh or both unavailable. Negative current means a discharging pack. */
#define RX_BATTERY_VERSION 1U
#define RX_CAPACITY_UNKNOWN 0U
#define RX_CAPACITY_CHARGE 1U
#define RX_CAPACITY_ENERGY_ESTIMATE 2U
#define RX_CURRENT_VALID 1U
#define RX_CURRENT_FROM_POWER 2U
struct rx_battery {
    unsigned int version, bytes;
    int online, present, charging, percent;
    int current_mah, full_mah, voltage_mv, amperage_ma, minutes, cycles;
    unsigned int capacity_source, flags, resume_count, reserved;
};

static inline int rx_battery_valid(const struct rx_battery *p)
{
    if (!p || p->version != RX_BATTERY_VERSION || p->bytes != sizeof(*p) ||
        p->reserved || p->flags & ~(RX_CURRENT_VALID|RX_CURRENT_FROM_POWER) ||
        p->charging < -1 || p->charging > 1 || p->present < -1 || p->present > 1 ||
        p->online < -1 || p->online > 1 || p->percent < -1 || p->percent > 100 ||
        p->voltage_mv < -1 || p->minutes < -1 || p->cycles < -1 ||
        p->capacity_source > RX_CAPACITY_ENERGY_ESTIMATE)
        return 0;
    if (!(p->flags & RX_CURRENT_VALID) && (p->amperage_ma || p->flags))
        return 0;
    if (p->present != 1 && (p->capacity_source || p->flags ||
        p->percent != -1 || p->charging != -1 || p->minutes != -1 ||
        p->voltage_mv != -1 || p->cycles != -1))
        return 0;
    if (p->capacity_source == RX_CAPACITY_UNKNOWN)
        return p->current_mah == -1 && p->full_mah == -1;
    return p->full_mah > 0 && p->current_mah >= 0 && p->current_mah <= p->full_mah;
}
#endif
