// SPDX-License-Identifier: APSL-2.0
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ryxunx_console.h"
#include "iso_font.c"
#include "blit.inc"

static uint32_t pixels[RX_CONSOLE_HEIGHT*RX_CONSOLE_WIDTH+1];

int main(void)
{
    struct rx_console_line line = {
        .version=RX_CONSOLE_VERSION, .foreground=0xFFAB23, .background=0x103144,
        .count=1, .text={'R'}
    };
    pixels[RX_CONSOLE_HEIGHT*RX_CONSOLE_WIDTH]=0xdeadbeef;
    assert(!rx_valid_line(NULL));
    for (unsigned scale=1; scale<=4; ++scale) {
        line.scale = scale;
        line.y = RX_CONSOLE_HEIGHT-16*scale;
        line.x = RX_CONSOLE_WIDTH-8*scale;
        for (unsigned c=0; c<256; ++c) {
            line.text[0] = c;
            assert(rx_console_blit(pixels,&line)==0);
            for (unsigned y=0; y<16*scale; ++y) {
                for (unsigned x=0; x<8*scale; ++x) {
                    unsigned mask = iso_font[16*c + y/scale] & (1U << (x/scale));
                    uint32_t color = pixels[(line.y+y)*RX_CONSOLE_WIDTH+line.x+x];
                    assert(color == (mask ? line.foreground : line.background));
                }
            }
        }
        line.x++;
        assert(rx_console_blit(pixels,&line)<0);
        line.x--;
        line.y++;
        assert(rx_console_blit(pixels,&line)<0);
    }
    line.x = line.y = 0;
    line.count = RX_CONSOLE_CHARS+1;
    assert(!rx_valid_line(&line));
    line.count = 1;
    line.scale = 0;
    assert(!rx_valid_line(&line));
    line.scale = 1;
    line.x = UINT32_MAX;
    assert(!rx_valid_line(&line));
    assert(pixels[RX_CONSOLE_HEIGHT*RX_CONSOLE_WIDTH]==0xdeadbeef);
    puts("RX PASS XNU font 256 glyphs x 4 scales + surface bounds");
}
