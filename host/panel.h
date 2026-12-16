/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_PANEL_H
#define RYXUNX_PANEL_H
#include <stdint.h>
#include <stddef.h>
#include <xf86drmMode.h>

/* Match the nominal rate to within 0.5 Hz. Some EDIDs list multiple rates
 * for the same dimensions or round 143.98 to 144. Never invent a timing. */
static inline unsigned rx_millihz(const drmModeModeInfo *m)
{
    uint64_t period = (uint64_t)m->htotal * m->vtotal;
    if (!period || !m->clock || !m->hdisplay || !m->vdisplay ||
        (m->flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)) ||
        m->vscan > 1)
        return 0;
    return ((uint64_t)m->clock * 1000000 + period / 2) / period;
}

static inline const drmModeModeInfo *rx_mode(const drmModeModeInfo *m, int n,
                                             int w, int h, unsigned hz)
{
    const drmModeModeInfo *pick = NULL;
    for (int i = 0; i < n; ++i) {
        unsigned rate = rx_millihz(m + i);
        if (!rate || (w && m[i].hdisplay != w) || (h && m[i].vdisplay != h) ||
            (hz && (rate + 500) / 1000 != hz))
            continue;
        if (!pick || (m[i].type & DRM_MODE_TYPE_PREFERRED))
            pick = m + i;
    }
    return pick;
}

/* The Pocket 4's panel has its right edge uppermost. Store the desktop
 * clockwise into the panel and apply the inverse to digitizer coordinates.
 * Input and output pitches are independent. Only the dirty rows rotate. */
static inline void rx_scanout(uint32_t *dst, size_t stride, const uint32_t *src,
                              size_t width, size_t height, size_t top, size_t end)
{
    for (size_t base = 0; base < width; base += 32)
        for (size_t row = top; row < end; row += 32)
            for (size_t x = base; x < width && x < base + 32; ++x)
                for (size_t y = row; y < end && y < row + 32; ++y)
                    dst[x * stride + (height - 1 - y)] = src[y * width + x];
}

static inline double rx_axis(int value, int min, int max)
{
    if (value <= min) return 0;
    if (value >= max) return 1;
    return ((double)value - min) / ((double)max - min);
}

static inline void rx_touch(const int value[2], const int min[2], const int max[2],
                            int right_up, int w, int h, double *x, double *y)
{
    double a = rx_axis(value[0], min[0], max[0]);
    double b = rx_axis(value[1], min[1], max[1]);
    *x = (right_up ? b : a) * (w - 1);
    *y = (right_up ? 1 - a : b) * (h - 1);
}
#endif
