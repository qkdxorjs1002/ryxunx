/* SPDX-License-Identifier: GPL-2.0-only */
/* Transparent H4 transport for an already unowned Linux controller.
 * No vendor emulation, fabricated responses, frame logging or forced
 * changes to the controller's power or ownership. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef RX_HCI_TEST
#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#endif
#include "h4.h"

static volatile sig_atomic_t stop;
static void finish(int sig) { (void)sig; stop=1; }
static int again(void)
{
    return errno==EAGAIN || errno==EINTR || errno==EWOULDBLOCK;
}

/* One complete controller packet may be pending delivery to XNU and
 * one bounded stream buffer may be pending transmission. Never discard
 * a partial write, and never mix frames on controller reconnect. */
static int bridge(int ch, int radio)
{
    uint8_t tx[RX_H4_MAX],rx[RX_H4_MAX];
    size_t used=0,offset=0,pending=0;
    unsigned sent=0,received=0,advertising=0;
    while (!stop) {
        int size=rx_h4_length(tx,used,1);
        if (size<0) return 2;
        int complete=size && used>=(size_t)size;
        struct pollfd f[2]={
            {.fd=ch,.events=(!complete?POLLIN:0) | (pending?POLLOUT:0)},
            {.fd=radio,.events=(complete?POLLOUT:0) | (!pending?POLLIN:0)}
        };
        int n=poll(f,2,500);
        if (n<0 && errno==EINTR) continue;
        if (n<0 || (f[1].revents&(POLLHUP|POLLERR|POLLNVAL))) return 3;
        if (f[0].revents&POLLHUP) break;
        if (f[0].revents&(POLLERR|POLLNVAL)) return 4;
        if (f[0].revents&POLLIN) {
            ssize_t r=read(ch,tx+used,sizeof(tx)-used);
            if (r==0) break;
            if (r<0 && !again()) return 5;
            if (r>0) used+=(size_t)r;
        }
        if (f[1].revents&POLLOUT) {
            ssize_t r=send(radio,tx,(size_t)size,MSG_NOSIGNAL);
            if (r==size) {
                used-=size;
                memmove(tx,tx+size,used);
                if (!sent++) puts("RX HCI controller received first frame");
            } else if (r>=0 || !again()) return 6;
        }
        if (f[1].revents&POLLIN) {
            ssize_t r=recv(radio,rx,sizeof(rx),MSG_TRUNC);
            if (!r || r>(ssize_t)sizeof(rx) || (r<0 && !again())) return 7;
            if (r>0) {
                if (rx_h4_length(rx,(size_t)r,0)!=r) return 8;
                pending=(size_t)r;
                offset=0;
            }
        }
        if (f[0].revents&POLLOUT) {
            ssize_t r=write(ch,rx+offset,pending);
            if (r<=0 && (r==0 || !again())) return 9;
            if (r>0) {
                offset+=(size_t)r;
                pending-=(size_t)r;
                if (!pending && !received++) puts("RX HCI sent first controller frame to FKI");
                if (!pending && rx_h4_advertising(rx,offset) && !advertising++)
                    puts("RX HCI relayed LE advertising report to FKI");
            }
        }
    }
    return 0;
}

#ifndef RX_HCI_TEST
int main(void)
{
    char path[512];
    ssize_t n=readlink("/sys/class/bluetooth/hci0",path,sizeof(path)-1);
    if (n<0 || n>=(ssize_t)sizeof(path)-1) return 1;
    path[n]=0;
    if (!strstr(path,"/virtual/") && !strstr(path,"vhci")) return 1;
    signal(SIGPIPE,SIG_IGN);
    signal(SIGTERM,finish);
    signal(SIGINT,finish);
    setvbuf(stdout,NULL,_IOLBF,0);
    struct sockaddr_hci a={.hci_family=AF_BLUETOOTH,.hci_dev=0,.hci_channel=HCI_CHANNEL_USER};
    /* The VHCI sysfs node appears before the controller finishes setup.
     * Retry only transient states. Never issue HCIDEVDOWN to steal it. */
    int fd=-1;
    for (int attempt=0; attempt<50 && !stop; ++attempt) {
        fd=socket(AF_BLUETOOTH,SOCK_RAW|SOCK_CLOEXEC|SOCK_NONBLOCK,BTPROTO_HCI);
        if (fd<0) return 1;
        if (!bind(fd,(struct sockaddr *)&a,sizeof(a))) break;
        int error=errno;
        close(fd);
        fd=-1;
        if (error!=EBUSY && error!=ENODEV && error!=EAGAIN && error!=EINTR) {
            fprintf(stderr,"RX FAIL virtual HCI bind error=%d\n",error);
            return 1;
        }
        usleep(100000);
    }
    if (fd<0) { fputs("RX FAIL virtual HCI unavailable\n",stderr);return 1; }
    int ch=open("/dev/xnu-chan1",O_RDWR|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
    if (ch<0) { close(fd);return 1; }
    puts("RX HCI bound to virtual HCI_CHANNEL_USER");
    int status=bridge(ch,fd);
    if (status) printf("RX FAIL hosted H4 transport stage=%d\n",status);
    close(ch);
    close(fd);
    return status;
}
#endif
