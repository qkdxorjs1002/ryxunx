/* SPDX-License-Identifier: APSL-2.0 */

/* Apply the same conversion math to the hardware clock pair and to
 * the TSC plus the host-supplied FKI monotonic reference clock. */
static int
rx_apply_timebase(uint64_t cpu, uint64_t reference)
{
    if (reference < Mega || cpu < reference || cpu > 100ULL * Giga) {
        return -1;
    }
    busFreq = reference;
    tscFreq = cpu;
    busFCvtt2n = (Giga << 32) / busFreq;
    tscFCvtt2n = (Giga << 32) / tscFreq;
    busFCvtn2t = 0xFFFFFFFFFFFFFFFFULL / busFCvtt2n;
    tscFCvtn2t = 0xFFFFFFFFFFFFFFFFULL / tscFCvtt2n;
    tscGranularity = tscFreq / busFreq;
    bus2tsc = tmrCvt(busFCvtt2n, tscFCvtn2t);
    return 0;
}

#if defined(__x86_64__) && DEVELOPMENT
#include "ryxunx_hosted.h"

__attribute__((used, noinline)) static int
rx_fki_clock_init(struct rx_xnu_machine *out)
{
    if (!out || out->version != RX_MACHINE_VERSION || out->size != sizeof(*out) ||
        out->family != 0x1a || out->reference_hz != Giga) {
        return -1;
    }
    if (!tscFreq && !busFreq && rx_apply_timebase(out->tsc_hz, out->reference_hz)) {
        return -2;
    }
    if (!tscFreq || !busFreq || tscFreq != out->tsc_hz || busFreq != out->reference_hz) {
        return -3;
    }
    out->elapsed_ns = tmrCvt(tscFreq, tscFCvtt2n);
    out->elapsed_tsc = tmrCvt(out->elapsed_ns, tscFCvtn2t);
    return 0;
}
#endif
