// SPDX-License-Identifier: APSL-2.0
/* Unit tests for Linux quantities, the x86_64 snapshot ABI and retry logic. */
#include <assert.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "rx_battery_convert.h"
#include "ryxunx_power.c"

static struct rx_battery first, second;
static pthread_barrier_t ready;

static void *reader(void *opaque)
{
    unsigned count = 0;
    pthread_barrier_wait(&ready);
    for (unsigned i=0; i<50000; ++i) {
        struct rx_battery sample;
        int rc = ryxunx_power_read(&sample,sizeof(sample));
        if (rc == -11) continue;
        assert(!rc && rx_battery_valid(&sample));
        assert(!memcmp(&sample,&first,sizeof(sample)) || !memcmp(&sample,&second,sizeof(sample)));
        ++count;
    }
    *(unsigned *)opaque = count;
    return NULL;
}

int main(void)
{
    struct fki_power raw = {
        .online=0,.present=1,.percent=75,.charging=0,.voltage_uv=11400000,
        .design_uv=11500000,.charge_uah=-1,.full_uah=-1,.energy_uwh=36000000,.full_uwh=48000000,
        .current_ua=-1,.power_uw=7200000,.direction=-1,.remaining_sec=-1,.cycles=-1
    };
    struct rx_battery out;
    assert(ryxunx_power_read(&out,sizeof(out)) == -19);
    assert(ryxunx_power_read(&out,sizeof(out)-1) == -22);
    first=rx_convert_battery(&raw);
    assert(rx_battery_valid(&first) && first.capacity_source==RX_CAPACITY_ENERGY_ESTIMATE);
    assert(first.current_mah==3130 && first.full_mah==4174 && first.voltage_mv==11400);
    assert(first.amperage_ma==-632 && first.flags==(RX_CURRENT_VALID|RX_CURRENT_FROM_POWER));
    assert(first.minutes==-1 && first.cycles==-1);
    raw.direction=1; raw.online=1; raw.charging=1; raw.percent=76; raw.voltage_uv=11850000;
    raw.energy_uwh=36480000; raw.power_uw=12400000; raw.resume_count=1;
    second=rx_convert_battery(&raw);
    assert(second.current_mah==3172 && second.full_mah==4174 && second.amperage_ma==1046);
    assert(second.resume_count==1);
    raw.charge_uah=3040000; raw.full_uah=4000000; raw.current_ua=1300000; raw.remaining_sec=1875;
    out=rx_convert_battery(&raw);
    assert(out.capacity_source==RX_CAPACITY_CHARGE && out.flags==RX_CURRENT_VALID);
    assert(out.current_mah==3040 && out.full_mah==4000 && out.amperage_ma==1300 && out.minutes==31);
    raw.charge_uah=-1; raw.design_uv=0; raw.direction=0;
    out=rx_convert_battery(&raw);
    assert(rx_battery_valid(&out) && !out.capacity_source && out.current_mah==-1);
    assert(!out.flags && out.percent==76 && out.voltage_mv==11850 && out.minutes==-1);
    raw.present=0;
    out=rx_convert_battery(&raw);
    assert(rx_battery_valid(&out) && out.percent==-1 && !out.flags && out.voltage_mv==-1);
    out.percent=50;
    assert(rx_fki_battery_publish(&out)==-22);
    assert(rx_per_volt(2147483647,1)==-1);
    out=first; out.version++;
    assert(rx_fki_battery_publish(&out)==-22);
    out=first; out.current_mah=out.full_mah+1;
    assert(rx_fki_battery_publish(&out)==-22);
    assert(rx_fki_battery_publish(&first)==0);
    pthread_t thread[4];
    unsigned totals[4]={};
    assert(!pthread_barrier_init(&ready,NULL,5));
    for (unsigned i=0;i<4;i++) assert(!pthread_create(thread+i,NULL,reader,totals+i));
    pthread_barrier_wait(&ready);
    for (unsigned i=0;i<50000;i++) assert(!rx_fki_battery_publish(i&1 ? &first : &second));
    for (unsigned i=0;i<4;i++) assert(!pthread_join(thread[i],NULL) && totals[i]);
    assert(!pthread_barrier_destroy(&ready));
    puts("RX PASS battery units, unavailable values, overflow, atomic snapshot and four readers");
    return 0;
}
