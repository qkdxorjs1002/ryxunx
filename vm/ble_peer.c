/* SPDX-License-Identifier: GPL-2.0-only */
/* Set up the *peer* of a private BlueZ VHCI pair. The controller for macOS
 * is never touched. Linux MGMT 1.x, little-endian messages, virtual index 1. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#include <bluetooth/l2cap.h>
#include "att_battery.h"

enum { COMPLETE=1, STATUS=2, READ_INFO=4, SET_POWER=5, SET_CONNECTABLE=7,
       SET_LE=13, SET_ADVERTISING=41, BUSY=10, INVALID_INDEX=17 };
enum { POWERED=1, CONNECTABLE=2, LE=1<<9, ADVERTISING=1<<10 };

static unsigned le16(const uint8_t *p)
{
    return p[0]+256u*p[1];
}

static int64_t now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC,&ts)) return -1;
    return (int64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
}

static int transact(int fd, unsigned op, uint32_t *settings, bdaddr_t *peer)
{
    uint8_t req[]={op,0,1,0,op!=READ_INFO,0,1},event[1024];
    size_t len=op==READ_INFO?6:7;
    ssize_t sent=send(fd,req,len,MSG_NOSIGNAL);
    if (sent!=(ssize_t)len) return sent<0 ? -errno : -EIO;
    int64_t until=now()+3000;
    for (;;) {
        int64_t left=until-now();
        if (left<=0 || left>3000) return -ETIMEDOUT;
        struct pollfd ready={.fd=fd,.events=POLLIN};
        int rc=poll(&ready,1,(int)left);
        if (rc<0 && errno==EINTR) continue;
        if (rc<=0) return rc ? -errno : -ETIMEDOUT;
        ssize_t n=recv(fd,event,sizeof(event),MSG_TRUNC);
        if (n<0) return -errno;
        if (n<6 || n>(ssize_t)sizeof(event) || le16(event+4)+6u!=(unsigned)n) return -EPROTO;
        unsigned kind=le16(event);
        if (le16(event+2)!=1 || (kind!=COMPLETE && kind!=STATUS)) continue;
        if (n<9 || le16(event+6)!=op) return -EPROTO;
        if (event[8]) return event[8];
        if (kind==STATUS) continue;
        size_t at=9+(op==READ_INFO ? 13 : 0);
        if ((size_t)n<at+4) return -EPROTO;
        if (op==READ_INFO) memcpy(peer,event+9,sizeof(*peer));
        *settings=le16(event+at) | le16(event+at+2)<<16;
        return 0;
    }
}

static int virtual_peer(void)
{
    char name[128],path[512];
    FILE *f=fopen("/sys/class/dmi/id/product_name","re");
    if (!f) return 0;
    int correct=fgets(name,sizeof(name),f) && !strcmp(name,"ryxunx-hosted-vm\n");
    fclose(f);
    ssize_t n=readlink("/sys/class/bluetooth/hci1",path,sizeof(path)-1);
    if (n<0 || n>=(ssize_t)sizeof(path)-1) return 0;
    path[n]=0;
    return correct && (strstr(path,"/virtual/") || strstr(path,"vhci"));
}

static int battery_client(int fd)
{
    struct rx_att_peer state={0};
    int read_seen=0,notify_seen=0;
    for (;;) {
        struct pollfd ready={.fd=fd,.events=POLLIN};
        int n=poll(&ready,1,350);
        if (n<0 && errno==EINTR) continue;
        if (n<0) return 1;
        if (ready.revents&(POLLHUP|POLLERR|POLLNVAL)) return 0;
        unsigned level=101;
        FILE *f=fopen("/sys/class/power_supply/BAT0/capacity","re");
        if (!f) return 1;
        int ok=fscanf(f,"%u",&level);
        fclose(f);
        if (ok!=1 || level>100) return 1;
        uint8_t q[23],out[23];
        if (ready.revents&POLLIN) {
            ssize_t size=recv(fd,q,sizeof(q),MSG_TRUNC);
            if (size<=0) return 0;
            if ((size_t)size>sizeof(q)) return 1;
            size_t length=rx_att_reply(&state,level,q,(size_t)size,out);
            if (length && send(fd,out,length,MSG_NOSIGNAL)!=(ssize_t)length) return 1;
            if (length==2 && out[0]==0x0b && !read_seen++) puts("RX LINK ATT battery read replied");
        }
        size_t length=rx_att_update(&state,level,out);
        if (length) {
            if (send(fd,out,length,MSG_NOSIGNAL)!=(ssize_t)length) return 1;
            if (!notify_seen++) puts("RX LINK ATT battery notification sent");
        }
    }
}

static int battery_server(const bdaddr_t *address)
{
    struct sockaddr_l2 local={.l2_family=AF_BLUETOOTH,.l2_cid=htobs(4),
                              .l2_bdaddr_type=BDADDR_LE_PUBLIC};
    bacpy(&local.l2_bdaddr,address);
    if (!bacmp(address,BDADDR_ANY)) return 1;
    int fd=socket(AF_BLUETOOTH,SOCK_SEQPACKET|SOCK_CLOEXEC,BTPROTO_L2CAP);
    if (fd<0 || bind(fd,(struct sockaddr *)&local,sizeof(local)) || listen(fd,1)) {
        perror("ATT peer");
        if (fd>=0) close(fd);
        return 1;
    }
    alarm(0);
    puts("RX LINK virtual BLE advertiser ready");
    puts("RX LINK virtual Battery Service ready");
    for (;;) {
        int client=accept4(fd,NULL,NULL,SOCK_CLOEXEC);
        if (client<0 && errno==EINTR) continue;
        if (client<0) { close(fd);return 1; }
        puts("RX LINK ATT peer connected");
        int error=battery_client(client);
        close(client);
        if (error) puts("RX FAIL virtual Battery Service transaction");
        puts("RX LINK ATT peer disconnected");
    }
}

int main(void)
{
    if (!virtual_peer()) return 1;
    setvbuf(stdout,NULL,_IOLBF,0);
    alarm(18);
    bdaddr_t peer={0};
    int fd=socket(AF_BLUETOOTH,SOCK_RAW|SOCK_CLOEXEC,BTPROTO_HCI);
    struct sockaddr_hci addr={.hci_family=AF_BLUETOOTH,.hci_dev=HCI_DEV_NONE,
                              .hci_channel=HCI_CHANNEL_CONTROL};
    if (fd<0 || bind(fd,(struct sockaddr *)&addr,sizeof(addr))) return 1;
    unsigned ops[]={READ_INFO,SET_LE,SET_POWER,SET_CONNECTABLE,SET_ADVERTISING,READ_INFO};
    uint32_t bits[]={0,LE,POWERED,CONNECTABLE,ADVERTISING,0},current=0;
    for (unsigned i=0;i<sizeof(ops)/sizeof(ops[0]);++i) {
        if (bits[i]&current) continue;
        int rc=0;
        for (int retry=0;retry<20;++retry) {
            rc=transact(fd,ops[i],&current,&peer);
            if (rc!=BUSY && rc!=INVALID_INDEX) break;
            usleep(50000);
        }
        if (rc) {
            fprintf(stderr,"RX FAIL virtual peer operation=%u status=%d\n",ops[i],rc);
            close(fd);
            return 1;
        }
    }
    close(fd);
    unsigned required=POWERED|CONNECTABLE|LE|ADVERTISING;
    if ((current&required)!=required) return 1;
    return battery_server(&peer);
}
