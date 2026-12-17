/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_TIMING_H
#define RYXUNX_TIMING_H
/* Include the DRM mode definitions first. Both KMS users use the clock
 * and line/frame periods read from the CRTC, independent of render FPS. */
#include <stdint.h>
static inline unsigned rx_scan_rate(uint32_t clock, uint16_t htotal,
                                    uint16_t vtotal, uint32_t flags, uint16_t vscan)
{
    uint64_t period = (uint64_t)htotal * vtotal;
    if (!clock || !period || vscan > 1 ||
        (flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)))
        return 0;
    uint64_t rate = ((uint64_t)clock * 1000000 + period/2) / period;
    return rate > UINT32_MAX - 500u ? 0 : (unsigned)rate;
}
#endif
