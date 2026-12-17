// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input.h>
int main(int argc, char **argv)
{
    struct { uint16_t type, code; int32_t value; } rec;
    int x=0, y=0, press=0, release=0;
    int motion = argc == 2 && !strcmp(argv[1], "motion");
    int touch = argc > 1 && !motion;
    int portrait = touch && argv[1][0] == 'p';
    while (fread(&rec, sizeof(rec), 1, stdin) == 1) {
        if (rec.type == EV_ABS && rec.code == ABS_X)
            x = abs(rec.value-(touch ? (portrait ? 16383 : 8191) : 23000)) < 30;
        if (rec.type == EV_ABS && rec.code == ABS_Y)
            y = abs(rec.value-(touch ? (portrait ? 24575 : 16383) : 10000)) < 30;
        if (rec.type == EV_KEY && rec.code == (touch ? BTN_LEFT : KEY_A)) {
            if (rec.value == 1 && x && y) press=1;
            if (rec.value == 0 && press) release=1;
        }
        if (motion && x && y) return 0;
        if (x && y && press && release) {
            puts(touch ? "RX PASS touch=direct-press-release" : "RX PASS usb-input=tablet+keyboard");
            return 0;
        }
    }
    fprintf(stderr, "input checks x=%d y=%d press=%d release=%d\n", x,y,press,release);
    return 1;
}
