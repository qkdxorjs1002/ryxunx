// SPDX-License-Identifier: GPL-2.0-only
/* Virtual direct digitizer for the isolated Linux guest, with nonzero
 * axis minima. Create before the VT opens and forward one primary contact. */
#include <assert.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <unistd.h>

static void send_event(int fd, int type, int code, int value)
{
    struct input_event ev = {.type=type, .code=code, .value=value};
    assert(write(fd, &ev, sizeof ev) == sizeof ev);
}

int main(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_CLOEXEC);
    struct uinput_setup setup = {.id.bustype=BUS_VIRTUAL, .name="ryxunx test touch"};
    struct uinput_abs_setup axis = {.absinfo={.minimum=100, .maximum=1100}};
    assert(fd >= 0);
    assert(ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT) == 0);
    assert(ioctl(fd, UI_SET_EVBIT, EV_ABS) == 0);
    assert(ioctl(fd, UI_SET_EVBIT, EV_KEY) == 0);
    assert(ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH) == 0);
    for (int a=ABS_X; a<=ABS_Y; ++a) {
        axis.code = a;
        assert(ioctl(fd, UI_ABS_SETUP, &axis) == 0);
    }
    assert(ioctl(fd, UI_DEV_SETUP, &setup) == 0);
    assert(ioctl(fd, UI_DEV_CREATE) == 0);
    int ready = open("/run/touch-ready", O_CREAT|O_EXCL|O_WRONLY, 0600);
    assert(ready >= 0);
    close(ready);
    int gate = open("/run/touch-go", O_RDONLY);
    char c;
    assert(gate >= 0 && read(gate, &c, 1) == 1);
    send_event(fd, EV_KEY, BTN_TOUCH, 1);
    send_event(fd, EV_ABS, ABS_X, 350);
    send_event(fd, EV_ABS, ABS_Y, 600);
    send_event(fd, EV_SYN, SYN_REPORT, 0);
    send_event(fd, EV_KEY, BTN_TOUCH, 0);
    send_event(fd, EV_SYN, SYN_REPORT, 0);
    assert(read(gate, &c, 1) == 1);
    return ioctl(fd, UI_DEV_DESTROY);
}
