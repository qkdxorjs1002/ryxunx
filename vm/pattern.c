// SPDX-License-Identifier: GPL-2.0-only
/* XNULinux fb_dump format, exercised with four calibration quadrants.
 * White 1-pixel dividers expose stride and scaling errors. */
#include <stdint.h>
#include <stdio.h>
int main(void)
{
    enum { W=2560, H=1600 };
    uint32_t line[W];
    const uint32_t c[4] = {0x1c415e, 0x2ab898, 0xf8be56, 0xcd4e67};
    struct { uint64_t seq; uint32_t w,h; } tail = {2,W,H};
    for (int y=0; y<H; ++y) {
        for (int x=0; x<W; ++x) {
            int edge = x==0 || y==0 || x==W/2 || y==H/2 || x==W-1 || y==H-1;
            line[x] = edge ? 0xffffff : c[(x >= W/2) + 2*(y >= H/2)];
        }
        if (fwrite(line, sizeof(line), 1, stdout) != 1) return 1;
    }
    return fwrite(&tail, sizeof(tail), 1, stdout) != 1 || fflush(stdout);
}
