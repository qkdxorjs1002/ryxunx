/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_PE_CONSOLE_H
#define RYXUNX_PE_CONSOLE_H
#include "../ryxunx_console.h"
_Static_assert(RX_VIDEO_PA == RX_CONSOLE_PA &&
               RX_VIDEO_BYTES == RX_CONSOLE_HEIGHT*RX_CONSOLE_WIDTH*4,
               "FKI console layout");

static int print_line(unsigned int y, unsigned int scale, unsigned int ink,
                      const char *text, int number, const char *suffix)
{
    struct rx_console_line line;
    line.version = RX_CONSOLE_VERSION;
    line.x = 160;
    line.y = y;
    line.scale = scale;
    line.foreground = ink;
    line.background = 0;
    line.reserved = 0;
    unsigned int n = 0;
    for (; *text && n < RX_CONSOLE_CHARS; ++text) line.text[n++] = *text;
    if (*text) return -1;
    if (number >= 0) {
        unsigned char digits[10];
        unsigned int count = 0;
        do {
            digits[count++] = '0' + number%10;
            number /= 10;
        } while (number);
        if (count > RX_CONSOLE_CHARS-n) return -1;
        while (count) line.text[n++] = digits[--count];
    }
    while (*suffix && n < RX_CONSOLE_CHARS) line.text[n++] = *suffix++;
    line.count = n;
    if (*suffix || !rx_valid_line(&line)) return -1;
    int (*render)(const struct rx_console_line *) =
        RX_FN(rx_fki_console_write, int (*)(const struct rx_console_line *));
    return render(&line);
}

/* Called only after this PE has checked the DT, boot args, ACPI power
 * and live GPT. Text goes through the linked XNU video console module. */
static int display_platform(struct rx_boot_record *r)
{
    const unsigned int teal=0x53dcc3, white=0xe6f1ff, gray=0x9bb3c9;
    if (r->wake_count > 999 || !r->darwin || !r->parsed_cpus ||
        r->observed_tsc / 1000000 > 100000) return -1;
    if (!r->wake_count) {
        if (print_line(160, 4, teal, "ryxunx", -1, "") ||
            print_line(276, 4, white, "Darwin ", r->darwin, "  /  x86_64  /  Early console") ||
            print_line(460, 3, gray, "Platform Expert   ", r->parsed_cpus, " logical CPUs") ||
            print_line(536, 3, gray, "Device tree       ", (int)(r->observed_tsc/1000000), " MHz TSC") ||
            print_line(612, 3, gray, "Display           ", r->video_width, " x 1600  /  Linux KMS") ||
            print_line(688, 3, gray, "Storage           ", (int)(r->disk_size>>20), " MiB  /  NVMe GPT") ||
            print_line(1180, 2, gray, "Development test   /   Kernel platform only", -1, ""))
            return -1;
#if RX_HAS_MACHINE
        if (print_line(1012, 3, gray, "Darwin clock      ",
                       (int)r->darwin_ns, " ns per TSC second"))
            return -1;
#endif
    }
    const char *source = r->power.online < 0 ? "unknown        " :
        !r->power.online ? "on battery     " :
        r->power.charging < 0 ? "AC connected   " :
        r->power.charging ? "AC charging    " : "AC idle        ";
    if (print_line(764, 3, gray, "Battery           ", r->power.percent,
                   r->power.percent < 0 ? "unknown    " : "%         ") ||
        print_line(840, 3, gray, "Power             ", -1, source) ||
        print_line(936, 3, teal, "Resume count      ", (int)r->wake_count, "   "))
        return -1;
    r->console_frames = (unsigned int)r->wake_count+1;
    return 0;
}
#endif
