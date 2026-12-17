// SPDX-License-Identifier: APSL-2.0
/* Same XNU driver API, PE transport and assembly yield as the VM. A
 * bounded harness substitutes only for the Linux side of each call. */
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define RX_TEST_IO 1
#include "../../xnu/ryxunx_io.c"
#include "../../xnu/pe/io.c"

int rx_io_native_test(unsigned int op,void *request)
{
    return rx_io_gate(op,request);
}

static struct rx_io wire;
static struct rx_boot_record r;
static int file;
static unsigned long long bytes;
enum mode { VALID, NO_RELEASE, BAD_ARP, EARLY_EOF, SYNC_ERROR, WRITE_BLOCKED };

static int transaction(unsigned op, enum mode mode)
{
    struct linux64_input_event records[] = {
        {3,0,23000},{3,1,10000},{1,30,1},{1,30,0}
    };
    unsigned char request[42];
    unsigned calls=0, sent=0, received=0, read=0, synced=0;
    memset(&wire,0,sizeof(wire));
    memset(&r,0,sizeof(r));
    r.request = op;
    r.session = 109;
    if (mode==NO_RELEASE) records[3].value=1;
    for (;;) {
        int result = rx_io_step(&r,&wire);
        if (result || wire.state == RX_IO_COMPLETE) {
            assert(!rx_io_active);
            if (!result) {
                if (op==RX_REQUEST_GPT) assert(calls==14 && synced==1 && r.disk_size==bytes);
                else assert(read==2 && sent==1 && received==2);
            }
            return result;
        }
        ++calls;
        assert(calls <= RX_IO_MAX_CALLS);
        if (op == RX_REQUEST_GPT) {
            assert(rx_read_request(&wire,r.session,calls,bytes));
            if (wire.op==RX_DISK_SIZE) {
                if (mode==WRITE_BLOCKED) {
                    unsigned char tmp[512]={};
                    /* No host write, even during an active read transaction. */
                    assert(linux64_disk_rw(1,tmp,sizeof(tmp),0)<0);
                }
                wire.result = bytes;
            } else if (wire.op==RX_DISK_SYNC) {
                ++synced;
                wire.result = mode==SYNC_ERROR ? -5 : 0;
            } else {
                wire.result = pread(file,wire.data,wire.length,wire.offset);
            }
        } else {
            assert(rx_device_request(&wire,r.session,calls));
            if (wire.op==RX_INPUT_READ) {
                if (!read++) {
                    memcpy(wire.data,records,sizeof(records));
                    wire.result = mode==EARLY_EOF ? 15 : sizeof(records);
                }
            } else if (wire.op==RX_NET_SEND) {
                assert(!sent++ && wire.length==42);
                memcpy(request,wire.data,sizeof(request));
                wire.result=42;
            } else {
                assert(sent && wire.op==RX_NET_RECV);
                if (received++) {
                    static const unsigned char peer[6]={2,8,8,8,8,9};
                    memcpy(wire.data,request+6,6);
                    memcpy(wire.data+6,peer,6);
                    memcpy(wire.data+12,request+12,9);
                    wire.data[21]=2;
                    memcpy(wire.data+22,peer,6);
                    memcpy(wire.data+28,request+38,4);
                    memcpy(wire.data+32,request+22,10);
                    if (mode==BAD_ARP) wire.data[28]^=1;
                    wire.result=42;
                }
            }
        }
        wire.state=RX_IO_REPLY;
    }
}

int main(int argc,char **argv)
{
    assert(argc==2);
    file = open(argv[1],O_RDONLY|O_NOFOLLOW);
    struct stat st;
    assert(file>=0 && !fstat(file,&st) && S_ISREG(st.st_mode));
    bytes=st.st_size;
    assert(!transaction(RX_REQUEST_GPT,VALID));
    assert(transaction(RX_REQUEST_GPT,SYNC_ERROR)==64);
    assert(!transaction(RX_REQUEST_GPT,WRITE_BLOCKED));
    assert(!transaction(RX_REQUEST_DEVICES,VALID));
    assert(transaction(RX_REQUEST_DEVICES,NO_RELEASE)==71);
    assert(transaction(RX_REQUEST_DEVICES,EARLY_EOF)==70);
    assert(transaction(RX_REQUEST_DEVICES,BAD_ARP)==75);
    assert(!transaction(RX_REQUEST_DEVICES,VALID));
    assert(!close(file));
    puts("RX PASS native device ABI: ARP, input frames, sync, negative replies, repeated attach");
    return 0;
}
