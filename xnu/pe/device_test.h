/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_PE_DEVICE_TEST_H
#define RYXUNX_PE_DEVICE_TEST_H
/* This is an early consumer of the same Darwin interfaces that the
 * upstream kexts import. No IOKit object or HID enumeration is implied.
 * All data belongs to the disposable test VM. */
static int check_input(void)
{
    __typeof__(&linux64_input_read) read_events =
        (__typeof__(&linux64_input_read))RX_XNU_linux64_input_read;
    struct linux64_input_event events[64];
    int x=0, y=0, pressed=0, released=0;
    for (unsigned int batch=0; batch<=RX_IO_BYTES/sizeof(events); ++batch) {
        long n = read_events(events,sizeof(events));
        if (n < 0 || n > (long)sizeof(events) || n % sizeof(events[0])) return 70;
        if (!n) return released ? 0 : 71;
        for (unsigned i=0; i<(unsigned long)n/sizeof(events[0]); ++i) {
            const struct linux64_input_event *e = &events[i];
            if (e->type==3 && e->code==0) x=e->value>22970 && e->value<23030;
            if (e->type==3 && e->code==1) y=e->value>9970 && e->value<10030;
            if (e->type==1 && e->code==30) {
                if (e->value==1 && x && y) pressed=1;
                if (!e->value && pressed) released=1;
            }
        }
    }
    return 72;
}

static int check_ethernet(void)
{
    static const unsigned char request[42] = {
        255,255,255,255,255,255, 2,0x58,0x4e,0x55,0,1, 8,6,
        0,1, 8,0, 6,4, 0,1,
        2,0x58,0x4e,0x55,0,1, 192,168,77,2,
        0,0,0,0,0,0, 192,168,77,1
    };
    __typeof__(&linux64_net_send) send = (__typeof__(&linux64_net_send))RX_XNU_linux64_net_send;
    __typeof__(&linux64_net_recv) recv = (__typeof__(&linux64_net_recv))RX_XNU_linux64_net_recv;
    unsigned char frame[1518];
    if (send(request,sizeof(request)) != sizeof(request)) return 73;
    for (unsigned int attempt=0; attempt<48; ++attempt) {
        long n = recv(frame,sizeof(frame));
        if (n < 0 || n > (long)sizeof(frame)) return 74;
        if (n < 42 || frame[21]!=2) continue;
        /* Reply from the isolated Linux interface to the XnuEthernet
         * address. Check both the Ethernet header and the ARP payload. */
        if (!__builtin_memcmp(frame,request+6,6) &&
            !__builtin_memcmp(frame+12,request+12,9) &&
            !__builtin_memcmp(frame+6,frame+22,6) &&
            !__builtin_memcmp(frame+28,request+38,4) &&
            !__builtin_memcmp(frame+32,request+22,10)) return 0;
    }
    return 75;
}

static int device_probe(void)
{
    int rc = check_input();
    return rc ? rc : check_ethernet();
}
#endif
