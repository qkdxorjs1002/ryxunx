/* SPDX-License-Identifier: GPL-2.0-only */
/* One ACPI power-button press inside the disposable Q35 test machine.
 * Never grab a keyboard or install an input hook on the build host. */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int power_button(int fd)
{
    struct input_id id;
    char name[80]={0};
    return ioctl(fd, EVIOCGID, &id)==0 && id.bustype==BUS_HOST &&
           ioctl(fd, EVIOCGNAME(sizeof(name)-1), name)>0 && !strcmp(name,"Power Button");
}

int main(void)
{
    char dmi[80]={0};
    FILE *f=fopen("/sys/class/dmi/id/product_name","re");
    if (!f || !fgets(dmi,sizeof(dmi),f) || strcmp(dmi,"ryxunx-hosted-vm\n"))
        return 1;
    fclose(f);
    struct pollfd buttons[4];
    unsigned count=0;
    for (int i=0;i<64;i++) {
        char path[80];
        snprintf(path,sizeof(path),"/dev/input/event%d",i);
        int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
        if (fd<0) continue;
        if (power_button(fd) && count<4)
            buttons[count++]=(struct pollfd){.fd=fd,.events=POLLIN};
        else
            close(fd);
    }
    if (!count) return 2;
    puts("RX PM waiting for ACPI button");
    fflush(stdout);
    for (;;) {
        int n=poll(buttons,count,-1);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return 3;
        for (unsigned i=0;i<count;i++) {
            if (buttons[i].revents&(POLLERR|POLLHUP|POLLNVAL)) return 4;
            if (!(buttons[i].revents&POLLIN)) continue;
            struct input_event event;
            while (read(buttons[i].fd,&event,sizeof(event))==sizeof(event)) {
                if (event.type==EV_KEY && event.code==KEY_POWER && event.value==1)
                    return 0;
            }
            if (errno!=EAGAIN && errno!=EINTR) return 5;
        }
    }
}
