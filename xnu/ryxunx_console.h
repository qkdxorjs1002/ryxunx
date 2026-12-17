/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_CONSOLE_H
#define RYXUNX_CONSOLE_H
#include <stdint.h>

/* Fixed logical XRGB surface in the early development world. Linux KMS
 * rotates the surface to the panel. XNU has no host MMIO mapping. */
#define RX_CONSOLE_VERSION 1
#define RX_CONSOLE_WIDTH 2560U
#define RX_CONSOLE_HEIGHT 1600U
#define RX_CONSOLE_PA 0x1c000000U
#define RX_CONSOLE_CHARS 96
struct rx_console_line {
    uint32_t version, x, y, scale;
    uint32_t foreground, background, count, reserved;
    unsigned char text[RX_CONSOLE_CHARS];
};

static inline int
rx_valid_line(const struct rx_console_line *line)
{
    if (!line || line->version != RX_CONSOLE_VERSION || line->reserved ||
        !line->scale || line->scale > 4 || !line->count ||
        line->count > RX_CONSOLE_CHARS ||
        line->x >= RX_CONSOLE_WIDTH || line->y >= RX_CONSOLE_HEIGHT ||
        ((line->foreground | line->background) & 0xff000000U))
        return 0;
    return line->count * 8U * line->scale <= RX_CONSOLE_WIDTH - line->x &&
        16U * line->scale <= RX_CONSOLE_HEIGHT - line->y;
}
#endif
