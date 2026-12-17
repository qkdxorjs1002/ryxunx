/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RYXUNX_TEST_TARGET_H
#define RYXUNX_TEST_TARGET_H

#include <stddef.h>
#include <stdint.h>

/* Same expected BGRA8 surface on Intel Metal and on the translated AIR
 * path. Vary the scissor to catch stale frames and pitch/origin errors. */
enum { RX_WIDTH = 2560, RX_HEIGHT = 1600, RX_STRIDE = 4*RX_WIDTH,
       RX_PIXELS = RX_WIDTH*RX_HEIGHT, RX_PASSES = 3 };

struct rx_clip { unsigned int x, y, w, h; };
static const struct rx_clip rx_clips[RX_PASSES] = {
    { 0, 0, RX_WIDTH, RX_HEIGHT },
    { 71, 37, RX_WIDTH-202, RX_HEIGHT-100 },
    { RX_WIDTH/2, RX_HEIGHT/2, 3, 5 }
};

static inline uint32_t rx_expected(unsigned int x, unsigned int y, struct rx_clip clip)
{
    uint32_t clear = 0xff000000U;
    if (x < clip.x || y < clip.y || x-clip.x >= clip.w || y-clip.y >= clip.h)
        return clear;
    return clear | (x & 64 ? 0xff0000U : 0) | (y & 64 ? 0xff00U : 0) | 0xffU;
}

static inline size_t rx_mismatches(const uint32_t *pixels, struct rx_clip clip)
{
    size_t count = 0;
    for (unsigned int y = 0; y < RX_HEIGHT; ++y)
        for (unsigned int x = 0; x < RX_WIDTH; ++x)
            count += pixels[y*RX_WIDTH+x] != rx_expected(x,y,clip);
    return count;
}
#endif
