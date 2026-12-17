// SPDX-License-Identifier: APSL-2.0
/* Unit-test FKI conversion bounds independently of XNU's x86 assembly.
 * The linked VM additionally exercises XNU's tmrCvt on every FKI CPU. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ryxunx_hosted.h"

#define DEVELOPMENT 1
#define Mega 1000000ULL
#define Giga 1000000000ULL
static uint64_t busFreq, tscFreq, busFCvtt2n, tscFCvtt2n;
static uint64_t busFCvtn2t, tscFCvtn2t, tscGranularity, bus2tsc;

static uint64_t tmrCvt(uint64_t ticks, uint64_t scale)
{
    return scale == 1 ? ticks : (uint64_t)(((__uint128_t)ticks * scale) >> 32);
}

#include "ryxunx_clock.inc"

int main(void)
{
    struct rx_xnu_machine m = {
        .version=RX_MACHINE_VERSION, .size=sizeof(m), .family=0x1a,
        .tsc_hz=1996250000, .reference_hz=Giga
    };
    assert(rx_fki_clock_init(NULL) < 0);
    --m.size;
    assert(rx_fki_clock_init(&m) < 0);
    ++m.size;
    --m.reference_hz;
    assert(rx_fki_clock_init(&m) < 0);
    ++m.reference_hz;
    m.tsc_hz = Giga-1;
    assert(rx_fki_clock_init(&m) < 0 && !tscFreq && !busFreq);
    m.tsc_hz = 100*Giga+1;
    assert(rx_fki_clock_init(&m) < 0 && !tscFreq && !busFreq);
    const uint64_t rates[] = {Giga, 1996250000, 2000000000, 3279999188, 5*Giga, 100*Giga};
    for (unsigned i = 0; i < sizeof(rates)/sizeof(rates[0]); ++i) {
        busFreq = tscFreq = 0;
        m.tsc_hz = rates[i];
        assert(!rx_fki_clock_init(&m));
        assert(!rx_fki_clock_init(&m));
        uint64_t loss = 1+(tscFreq >> 32);
        assert(busFreq == Giga && tscFreq == rates[i] && bus2tsc);
        assert(m.elapsed_ns <= Giga && m.elapsed_ns >= Giga-loss);
        assert(m.elapsed_tsc <= rates[i]+loss*(rates[i]/Giga+1));
        assert(m.elapsed_tsc >= rates[i]-(loss+1)*(rates[i]/Giga+1));
        ++m.tsc_hz;
        assert(rx_fki_clock_init(&m) < 0 && tscFreq == rates[i]);
    }
    puts("RX PASS hosted timebase conversion, invalid clocks, stale frequency");
    return 0;
}
