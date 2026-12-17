/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_BATTERY_CONVERT_H
#define RYXUNX_BATTERY_CONVERT_H
#include "fki_power.h"
#include "rx_battery.h"

/* Both input units are micro-units, so energy/voltage is Ah and
 * power/voltage is A. Use the rated voltage for both capacities: using
 * instantaneous volts would change the reported capacity while charging. */
static inline int rx_per_volt(int raw, int voltage)
{
    if (raw < 0 || voltage <= 0) return -1;
    long long value = (1000LL*raw + voltage/2) / voltage;
    return value > 2147483647 ? -1 : (int)value;
}

static inline int rx_milli(int raw)
{
    return raw < 0 ? -1 : (int)(((long long)raw + 500) / 1000);
}

static inline struct rx_battery rx_convert_battery(const struct fki_power *s)
{
    struct rx_battery out = {
        .version=RX_BATTERY_VERSION, .bytes=sizeof(out), .online=s->online,
        .present=s->present, .charging=-1, .percent=-1,
        .current_mah=-1, .full_mah=-1, .voltage_mv=-1, .minutes=-1, .cycles=-1,
        .resume_count=s->resume_count
    };
    if (s->present != 1) return out;
    out.charging=s->charging;
    out.percent=s->percent;
    out.voltage_mv=rx_milli(s->voltage_uv);
    out.cycles=s->cycles;
    int now=rx_milli(s->charge_uah), full=rx_milli(s->full_uah);
    unsigned int source=RX_CAPACITY_CHARGE;
    if (now < 0 || full <= 0 || now > full) {
        now=rx_per_volt(s->energy_uwh,s->design_uv);
        full=rx_per_volt(s->full_uwh,s->design_uv);
        source=RX_CAPACITY_ENERGY_ESTIMATE;
    }
    if (now >= 0 && full > 0 && now <= full) {
        out.current_mah=now;
        out.full_mah=full;
        out.capacity_source=source;
    }
    if (s->direction == -1 || s->direction == 1) {
        int ma=rx_milli(s->current_ua);
        if (ma < 0) {
            ma=rx_per_volt(s->power_uw,s->voltage_uv);
            if (ma >= 0) out.flags |= RX_CURRENT_FROM_POWER;
        }
        if (ma >= 0) {
            out.amperage_ma=s->direction*ma;
            out.flags |= RX_CURRENT_VALID;
        }
        if (s->remaining_sec >= 0)
            out.minutes=(int)(((long long)s->remaining_sec+30)/60);
    }
    return out;
}
#endif
