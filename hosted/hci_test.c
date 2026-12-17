/* SPDX-License-Identifier: GPL-2.0-only */
/* A stream pair simulates partial channel reads and a sequenced packet
 * socket exercises packet boundaries. No HCI device is opened by this test. */
#define RX_HCI_TEST
#include "hci.c"
#include <assert.h>
#include <sys/wait.h>

int main(void)
{
    int c[2],r[2];
    uint8_t data[800];
    const uint8_t reset[]={1,3,12,0};
    const uint8_t vendor[]={1,0xfe,0xfc,2,0x55,0xaa};
    const uint8_t event[]={4,0x0e,0x0c,1,1,0x10,0,12,0x10,0,12,2,0,1,1};
    const uint8_t acl[]={2,0,0,0xff,0xff};
    const uint8_t iso[]={5,0,0,0x0a,0x80};
    uint8_t ad[]={4,0x3e,15,2,1,0,1,0,0,0,0,0,0,3,2,1,6,0xc0};
    assert(rx_h4_advertising(ad,sizeof(ad)));
    for (size_t i=0; i<sizeof(ad); i++) assert(!rx_h4_advertising(ad,i));
    assert(!rx_h4_advertising(event,sizeof(event)));
    ad[4]=2;
    assert(!rx_h4_advertising(ad,sizeof(ad)));
    ad[4]=1;
    ad[13]=32;
    assert(!rx_h4_advertising(ad,sizeof(ad)));
    ad[13]=0;
    assert(!rx_h4_advertising(ad,sizeof(ad)));
    assert(rx_h4_length(NULL,0,0)==0);
    for (int i=1;i<4;++i) assert(!rx_h4_length(reset,i,1));
    assert(rx_h4_length(acl,sizeof(acl),1)==RX_H4_MAX);
    assert(rx_h4_length(iso,sizeof(iso),1)==15);
    assert(rx_h4_length(event,sizeof(event),1)<0);
    assert(rx_h4_length(reset,sizeof(reset),0)<0);
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,c));
    assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,r));
    pid_t child=fork();
    assert(child>=0);
    if (!child) {
        signal(SIGTERM,finish);
        close(c[0]);close(r[0]);
        _exit(bridge(c[1],r[1]));
    }
    alarm(6);
    close(c[1]);close(r[1]);
    assert(write(c[0],reset,2)==2);
    struct pollfd p={.fd=r[0],.events=POLLIN};
    assert(!poll(&p,1,30));
    memcpy(data,reset+2,2);
    memcpy(data+2,vendor,sizeof(vendor));
    assert(write(c[0],data,2+sizeof(vendor))==2+sizeof(vendor));
    assert(recv(r[0],data,sizeof(data),0)==sizeof(reset));
    assert(!memcmp(data,reset,sizeof(reset)));
    assert(recv(r[0],data,sizeof(data),0)==sizeof(vendor));
    assert(!memcmp(data,vendor,sizeof(vendor)));
    assert(send(r[0],event,sizeof(event),0)==sizeof(event));
    assert(recv(c[0],data,sizeof(event),MSG_WAITALL)==sizeof(event));
    assert(!memcmp(data,event,sizeof(event)));
    close(c[0]);
    int status;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
    close(r[0]);
    alarm(0);
    puts("RX PASS H4 fragmented stream, command boundaries and unchanged controller events");
}
