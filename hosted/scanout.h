/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_HOSTED_SCANOUT_H
#define RYXUNX_HOSTED_SCANOUT_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "../host/panel.h"
#include "../host/mirror.h"

/* The XNU framebuffer stays in logical orientation. Compare against the
 * history of the actual back buffer. KMS scanout can have a padded pitch.
 * In a smaller desktop mode fit in logical space before rotation. */
static inline int rx_right_up(uint32_t *dst, size_t pitch, uint32_t physical_w,
                              uint32_t physical_h, const uint32_t *src, size_t bytes,
                              uint32_t w, uint32_t h, uint32_t *prev, int valid)
{
    if (!w || !h || !physical_w || !physical_h || (pitch&3) ||
        pitch/4<physical_w || h>bytes/4/w || pitch>SIZE_MAX/physical_h)
        return -1;
    if (valid && !memcmp(src,prev,(size_t)w*h*4)) return 0;
    if (physical_h==w && physical_w==h) {
        uint32_t y=0;
        while (y<h) {
            while (valid && y<h && !memcmp(src+(size_t)y*w,prev+(size_t)y*w,w*4u)) ++y;
            uint32_t top=y;
            while (y<h && (!valid || memcmp(src+(size_t)y*w,prev+(size_t)y*w,w*4u))) ++y;
            if (top<y) rx_scanout(dst,pitch/4,src,w,h,top,y);
        }
    } else {
        struct rx_fit f=rx_fit_mode(w,h,physical_h,physical_w);
        if (!f.width || !f.height) return -1;
        if (!valid) memset(dst,0,pitch*physical_h);
        for (uint32_t x=0; x<f.width; ++x) {
            uint32_t sx=rx_sample(x,w,f.width);
            uint32_t *row=dst+(size_t)(x+f.left)*(pitch/4);
            for (uint32_t y=0; y<f.height; ++y)
                row[physical_w-1-(f.top+y)]=src[(size_t)rx_sample(y,h,f.height)*w+sx];
        }
    }
    memcpy(prev,src,(size_t)w*h*4);
    return 1;
}
#endif
