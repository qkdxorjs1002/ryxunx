// SPDX-License-Identifier: GPL-2.0-only
// Exercise the public Bluetooth Battery Service over two private BlueZ VHCI
// devices. Neither endpoint uses a real radio. This program is a VM test.
#include <errno.h>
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
        int percent = -1;
        FILE *f = fopen("/sys/class/power_supply/BAT0/capacity", "r");
        MUST(f && fscanf(f, "%d", &percent) == 1 && !fclose(f));
        MUST(percent >= 0 && percent <= 100);
        uint8_t reply[] = {0x0b, (uint8_t)percent};
        MUST(send(server, reply, sizeof(reply), MSG_NOSIGNAL) == (ssize_t)sizeof(reply));
        uint8_t received[4];
        MUST(recv(client, received, sizeof(received), MSG_TRUNC) == 2);
        MUST(received[0] == 0x0b && received[1] == 75);
    }
    close(client);
    close(server);
    close(listener);
    puts("RX PASS ble=vhci-gatt battery-service=75% reads=3");
    return 0;
}
