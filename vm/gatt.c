// SPDX-License-Identifier: GPL-2.0-only
// Exercise the public Bluetooth Battery Service over two private BlueZ VHCI
// devices. Neither endpoint uses a real radio. This program is a VM test.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <bluetooth/bluetooth.h>
#include <bluetooth/hci.h>
#include <bluetooth/hci_lib.h>
#include <bluetooth/l2cap.h>
#include "rx_io.h"

#define MUST(x) do { if (!(x)) { fprintf(stderr,"GATT: %s at %d (%s)\n", \
    #x, __LINE__, strerror(errno)); exit(EXIT_FAILURE); } } while (0)

static struct sockaddr_l2 endpoint(unsigned index)
{
    char path[256], buf[512];
    snprintf(path, sizeof(path), "/sys/class/bluetooth/hci%u", index);
    ssize_t n = readlink(path, buf, sizeof(buf)-1);
    MUST(n > 0 && (size_t)n < sizeof(buf)-1);
    buf[n] = 0;
    MUST(strstr(buf, "/virtual/") || strstr(buf, "vhci"));
    struct hci_dev_info info;
    MUST(hci_devinfo(index, &info) == 0);
    struct sockaddr_l2 sa = { .l2_family = AF_BLUETOOTH, .l2_cid = htobs(4),
                              .l2_bdaddr_type = BDADDR_LE_PUBLIC };
    bacpy(&sa.l2_bdaddr, &info.bdaddr);
    return sa;
}

static int open_att(const struct sockaddr_l2 *sa)
{
    int fd = socket(AF_BLUETOOTH, SOCK_SEQPACKET|SOCK_CLOEXEC, BTPROTO_L2CAP);
    MUST(fd >= 0);
    MUST(bind(fd, (const struct sockaddr *)sa, sizeof(*sa)) == 0);
    return fd;
}

static void pass(int sender, int receiver, const uint8_t *pdu, size_t n)
{
    uint8_t wire[24];
    MUST(n > 0 && n <= 23);
    MUST(send(sender, pdu, n, MSG_NOSIGNAL) == (ssize_t)n);
    MUST(recv(receiver, wire, sizeof(wire), MSG_TRUNC) == (ssize_t)n);
    MUST(!memcmp(wire, pdu, n));
}

static int capacity(void)
{
    int percent = -1;
    FILE *f = fopen("/sys/class/power_supply/BAT0/capacity", "r");
    MUST(f && fscanf(f, "%d", &percent) == 1 && !fclose(f));
    MUST(percent >= 0 && percent <= 100);
    return percent;
}

static struct rx_att_status status(int fd, unsigned phase, unsigned notifications)
{
    struct rx_att_status report;
    MUST(read(fd, &report, sizeof(report)) == sizeof(report));
    MUST(report.version == RX_IO_VERSION && report.phase == phase);
    MUST(report.notifications == notifications);
    return report;
}

/* Requests come from the guest: relay them byte-for-byte to a second
 * controller and independently check what the remote ATT peer receives. */
static void forward_request(int chan, int client, int server, const uint8_t *expected, size_t n)
{
    uint8_t frame[25], wire[24];
    MUST(n > 0 && n <= 23);
    MUST(read(chan, frame, sizeof(frame)) == (ssize_t)n+2);
    MUST(frame[0]==n && frame[1]==0);
    MUST(send(client, frame+2, n, MSG_NOSIGNAL) == (ssize_t)n);
    MUST(recv(server, wire, sizeof(wire), MSG_TRUNC) == (ssize_t)n);
    MUST(!memcmp(wire, expected, n));
}

static void forward_reply(int server, int client, int chan, int ctl, const uint8_t *pdu,
                          size_t n, int fragmented)
{
    uint8_t frame[25] = {(uint8_t)n, 0};
    MUST(n > 0 && n <= 23);
    MUST(send(server, pdu, n, MSG_NOSIGNAL) == (ssize_t)n);
    MUST(recv(client, frame+2, 23, MSG_TRUNC) == (ssize_t)n);
    if (fragmented) {
        MUST(write(chan, frame, 1)==1);
        struct rx_att_status partial=status(ctl,1,1);
        MUST(!partial.replies && !partial.disconnected);
    }
    ssize_t length=(ssize_t)n+2-fragmented;
    MUST(write(chan,frame+fragmented,length)==length);
}

/* Test failure and release independently of the working peer. Neither a
 * broken length prefix nor a premature peer close can poison a new link. */
static void broken_link(int malformed)
{
    int chan=open("/dev/xnu-chan1",O_RDWR|O_CLOEXEC|O_NONBLOCK);
    MUST(chan>=0);
    int ctl=open("/dev/ryxunx-att",O_RDONLY|O_CLOEXEC);
    MUST(ctl>=0);
    int busy=open("/dev/ryxunx-att",O_RDONLY|O_CLOEXEC);
    MUST(busy<0 && errno==EBUSY);
    uint8_t frame[25];
    MUST(read(chan,frame,sizeof(frame))==9 && frame[2]==0x10);
    struct rx_att_status report;
    MUST(read(ctl,&report,sizeof(report)-1)<0 && errno==EINVAL);
    if (malformed) {
        const uint8_t invalid[]={24,0};
        MUST(write(chan,invalid,sizeof(invalid))==sizeof(invalid));
        MUST(read(ctl,&report,sizeof(report))<0 && errno==EBADMSG);
        MUST(close(chan)==0);
    } else {
        MUST(close(chan)==0);
        MUST(read(ctl,&report,sizeof(report))<0 && errno==ENOTCONN);
    }
    MUST(close(ctl)==0);
}

static void darwin_gatt(int client, int server, uint8_t base, uint8_t high)
{
    int chan=open("/dev/xnu-chan1",O_RDWR|O_CLOEXEC|O_NONBLOCK);
    MUST(chan>=0);
    int ctl=open("/dev/ryxunx-att",O_RDONLY|O_CLOEXEC);
    MUST(ctl>=0);
    const uint8_t services[]={0x10,1,0,255,255,0,0x28};
    const uint8_t group[]={0x11,6,base,high,base+3,high,0x0f,0x18};
    forward_request(chan,client,server,services,sizeof(services));
    forward_reply(server,client,chan,ctl,group,sizeof(group),1);
    struct rx_att_status s=status(ctl,2,2);
    MUST(!s.replies && !s.disconnected);
    const uint8_t query[]={0x08,base,high,base+3,high,3,0x28};
    const uint8_t characteristic[]={0x09,7,base+1,high,0x02,base+2,high,0x19,0x2a};
    forward_request(chan,client,server,query,sizeof(query));
    forward_reply(server,client,chan,ctl,characteristic,sizeof(characteristic),0);
    s=status(ctl,3,3);
    MUST(!s.replies && !s.disconnected);
    for (unsigned i=0; i<3; ++i) {
        const uint8_t read_req[]={0x0a,base+2,high};
        forward_request(chan,client,server,read_req,sizeof(read_req));
        const uint8_t value[]={0x0b,(uint8_t)capacity()};
        forward_reply(server,client,chan,ctl,value,sizeof(value),0);
        s=status(ctl,i==2?4:3,i+4);
        MUST(s.replies==i+1 && s.percent==value[1] && s.percent==75 && !s.disconnected);
    }
    MUST(close(chan)==0);
    s=status(ctl,4,7);
    MUST(s.disconnected && s.replies==3);
    MUST(close(ctl)==0);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    struct sockaddr_l2 local = endpoint(0), remote = endpoint(1), peer = {0};
    MUST(bacmp(&local.l2_bdaddr, &remote.l2_bdaddr));
    int listener = open_att(&local);
    MUST(listen(listener, 1) == 0);
    int client = open_att(&remote);
    puts("RX CHECK GATT connect");
    MUST(connect(client, (const struct sockaddr *)&local, sizeof(local)) == 0);
    puts("RX CHECK GATT accept");
    socklen_t plen = sizeof(peer);
    int server = accept(listener, (struct sockaddr *)&peer, &plen);
    MUST(server >= 0 && plen >= sizeof(peer));
    MUST(!bacmp(&peer.l2_bdaddr, &remote.l2_bdaddr));
    MUST(peer.l2_cid == htobs(4) && peer.l2_bdaddr_type == BDADDR_LE_PUBLIC);
    puts("RX CHECK GATT discover");

    // ATT Read By Group Type (primary service), Read By Type (readable
    // characteristic), then repeated reads of Battery Level, UUID 0x2a19.
    const uint8_t service[] = {0x10,1,0,255,255,0,0x28};
    const uint8_t found[] = {0x11,6,1,0,3,0,0x0f,0x18};
    const uint8_t characteristic[] = {0x08,1,0,3,0,3,0x28};
    const uint8_t value[] = {0x09,7,2,0,0x02,3,0,0x19,0x2a};
    pass(client, server, service, sizeof(service));
    pass(server, client, found, sizeof(found));
    pass(client, server, characteristic, sizeof(characteristic));
    pass(server, client, value, sizeof(value));
    for (int i=0; i<3; i++) {
        const uint8_t read_value[] = {0x0a,3,0};
        pass(client, server, read_value, sizeof(read_value));
        uint8_t reply[] = {0x0b, (uint8_t)capacity()};
        MUST(send(server, reply, sizeof(reply), MSG_NOSIGNAL) == (ssize_t)sizeof(reply));
        uint8_t received[4];
        MUST(recv(client, received, sizeof(received), MSG_TRUNC) == 2);
        MUST(received[0] == 0x0b && received[1] == 75);
    }
    if (access("/chan-enabled", F_OK)==0) {
        puts("RX CHECK Darwin XnuChan Battery Service");
        broken_link(1);
        broken_link(0);
        puts("RX PASS Darwin XnuChan malformed packet, exclusive open and early disconnect");
        darwin_gatt(client,server,0x21,0);
        darwin_gatt(client,server,0x35,1);
        puts("RX PASS Darwin XnuChan BLE GATT reads=6 events=14 fragments=2 disconnects=2");
    }
    close(client);
    close(server);
    close(listener);
    puts("RX PASS ble=vhci-gatt battery-service=75% reads=3");
    return 0;
}
