/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_MIRROR_H
#define RYXUNX_MIRROR_H

#include <stdint.h>
#include <stddef.h>

struct rx_fit {
    uint32_t width, height, left, top;
};

/* Fit without stretching the display. Compute once per mode change. */
static inline struct rx_fit rx_fit_mode(uint32_t sw, uint32_t sh, uint32_t w, uint32_t h)
{
    struct rx_fit f = {0};
    if (!sw || !sh || !w || !h) return f;
    if ((uint64_t)w*sh <= (uint64_t)h*sw) {
        f.width = w;
        f.height = (uint64_t)w*sh/sw;
    } else {
        f.height = h;
        f.width = (uint64_t)h*sw/sh;
    }
    f.left = (w-f.width)/2;
    f.top = (h-f.height)/2;
    return f;
}

/* Pixel centers, without cumulative error or an out-of-range edge. */
static inline uint32_t rx_sample(uint32_t x, uint32_t src, uint32_t dst)
{
    return ((uint64_t)x*src + src/2)/dst;
}

struct rx_mirror_request {
    const char *card;
    const char *name;
    unsigned int width, height, hz;
};

/* The VT owns the KMS master lifetime. The mirror can share the primary
 * master's fd or manage one further card. Only one session per process. */
int rx_mirror_probe(const struct rx_mirror_request *request, int primary,
                    uint32_t active_conn, uint32_t active_crtc,
                    unsigned int width, unsigned int height);
void rx_mirror_frame(const void *src, size_t pitch, uint32_t top, uint32_t end);
void rx_mirror_release(void);
#endif
