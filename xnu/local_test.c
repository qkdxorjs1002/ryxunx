// SPDX-License-Identifier: APSL-2.0
/* Exercise registration failures without touching a segment register.
 * Only the on-screen VM runs the measured kernel's real GS accessors. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define MAX_CPUS 64
#define DEVELOPMENT 1
typedef struct cpu_data {
    struct cpu_data *cpu_this;
    uintptr_t cpu_active_thread;
    int cpu_running, cpu_number, cpu_phys_number;
} cpu_data_t;
static cpu_data_t scdatas[MAX_CPUS] = { [0].cpu_this = &scdatas[0] };
static cpu_data_t *cpu_data_ptr[MAX_CPUS] = { [0] = &scdatas[0] };
static cpu_data_t *selected;
static cpu_data_t *current_cpu_datap(void) { return selected->cpu_this; }
static cpu_data_t *cpu_datap(int n) { return cpu_data_ptr[n]; }
static int get_cpu_number(void) { return selected->cpu_number; }
static int get_cpu_phys_number(void) { return selected->cpu_phys_number; }
#include "ryxunx_local.inc"
#include "../linux/rx_thread.h"

static void check_thread_metrics(void)
{
    struct rx_thread_stats s={.version=RX_THREAD_VERSION,.cpu=9,.saved_bytes=80,
                              .stack_bytes=RX_THREAD_BYTES};
    assert(!rx_thread_valid(&s,9,0));
    for (unsigned i=1; i<=24; ++i) {
        ++s.starts;
        for (unsigned call=1; call<=14; ++call) {
            ++s.yields;
            s.switches+=2;
            assert(rx_thread_progress(&s,9,i-(call==1),s.yields-1,s.switches-2,call==1,1));
            assert(!rx_thread_valid(&s,9,0) && !rx_thread_valid(&s,10,1));
        }
        ++s.finishes;
        s.switches+=2;
        assert(rx_thread_progress(&s,9,i,s.yields,s.switches-2,0,0));
        assert(!rx_thread_progress(&s,9,i,s.yields,s.switches,0,0));
    }
    assert(s.switches==720 && s.yields==336);
    ++s.saved_bytes;
    assert(!rx_thread_valid(&s,9,0));
    s.saved_bytes=80;
    s.yields=UINT64_MAX;
    assert(!rx_thread_valid(&s,9,0));
    puts("RX PASS XNU switch accounting, stale sequence, bad CPU, saved size and overflow");
}

static int bind(unsigned int cpu, unsigned int apic)
{
    return rx_fki_bind_cpu(cpu,apic,(uintptr_t)selected);
}

int main(void)
{
    check_thread_metrics();
    assert(bind(MAX_CPUS,0) < 0 && bind(0,UINT32_MAX) < 0);
    for (unsigned int i=0;i<24;++i) {
        unsigned int id = i + 4*(i/8);
        selected = &scdatas[i];
        assert(!bind(i,id));
        assert(!bind(i,id));
        assert(bind(i,id+1) < 0);
        assert(cpu_data_ptr[i]==selected && selected->cpu_this==selected);
        assert(!selected->cpu_running && !selected->cpu_active_thread);
        selected = &scdatas[24];
        assert(bind(24,id) == -3);
    }
    selected = scdatas;
    assert(bind(1,1) == -5 && bind(24,32) == -5 && !cpu_data_ptr[24]);
    selected = &scdatas[24];
    scdatas[24].cpu_running=1;
    assert(bind(24,32)==-2 && !cpu_data_ptr[24]);
    selected = &scdatas[25];
    cpu_data_ptr[25]=scdatas;
    assert(bind(25,33)==-2 && cpu_data_ptr[25]==scdatas);
    selected = scdatas;
    assert(!bind(0,0));
    puts("RX PASS CPU registration 24 records, APIC holes, duplicate and wrong-context rejection");
    return 0;
}
