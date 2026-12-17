/* SPDX-License-Identifier: APSL-2.0 */
#if defined(__x86_64__) && DEVELOPMENT
#include "ryxunx_console.h"

static int
rx_console_blit(uint32_t *pixels, const struct rx_console_line *line)
{
	unsigned char glyph[ISO_CHAR_HEIGHT * ISO_CHAR_WIDTH];
	_Static_assert(ISO_CHAR_WIDTH == 8 && ISO_CHAR_HEIGHT == 16, "boot font size");
	if (!rx_valid_line(line)) {
		return -1;
	}
	for (uint32_t i = 0; i < line->count; ++i) {
		vc_render_char(line->text[i], glyph, 8);
		for (uint32_t y = 0; y < ISO_CHAR_HEIGHT * line->scale; ++y) {
			uint32_t start = (line->y + y) * RX_CONSOLE_WIDTH + line->x +
			    i * ISO_CHAR_WIDTH * line->scale;
			for (uint32_t x = 0; x < ISO_CHAR_WIDTH * line->scale; ++x) {
				unsigned int src = (y / line->scale) * ISO_CHAR_WIDTH + (x / line->scale);
				pixels[start + x] = glyph[src] ? line->foreground : line->background;
			}
		}
	}
	return 0;
}

/*
 * Pre-pmap console for the cooperative FKI bootstrap. vm_initialized is
 * false here, so the full console, VM mappings and its spin locks are
 * not available yet. Use the normal XNU boot font renderer on a bounded
 * line. The loader serializes calls and only maps an owned RAM surface.
 * No symbol is exported to userspace or to kernel extensions.
 */
__attribute__((used, noinline)) static int
rx_fki_console_write(const struct rx_console_line *line)
{
	PE_Video video;
	uint32_t cpus = 0;
	if (vm_initialized || gc_initialized ||
	    !PE_parse_boot_argn("ryxunx_cpus", &cpus, sizeof(cpus)) || !cpus ||
	    PE_current_console(&video) || video.v_width != RX_CONSOLE_WIDTH ||
	    video.v_height != RX_CONSOLE_HEIGHT || video.v_depth != 32 ||
	    video.v_baseAddr != RX_CONSOLE_PA) {
		return -1;
	}
	uint32_t *pixels = (uint32_t *)(VM_MIN_KERNEL_ADDRESS | video.v_baseAddr);
	return rx_console_blit(pixels, line);
}
#endif
