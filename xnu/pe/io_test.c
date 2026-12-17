// SPDX-License-Identifier: APSL-2.0
/* Run exactly the guest call stack and parser, using pread for the Linux
 * side. Damage is injected in replies, never into the image itself. */
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "io.h"

static struct rx_io wire;
static struct rx_boot_record r;
static int fd;
static unsigned long long bytes;
enum fault { NONE, SHORT_READ, OLD_REPLY, WRONG_SESSION, WRONG_PHASE, CHANGED_RANGE,
             BAD_PRIMARY, BAD_BACKUP, BAD_TABLE, BAD_SECOND_ARRAY, FAILED_HOST, BAD_PROBE };

static int stream(enum fault fault)
{
    memset(&wire,0,sizeof(wire));
    memset(&r,0,sizeof(r));
    r.request = RX_REQUEST_GPT;
    r.session = 0x429144;
    unsigned steps = 0;
    for (;;) {
        int err = rx_io_step(&r,&wire);
        if (err || wire.state == RX_IO_COMPLETE) {
            assert(wire.state == RX_IO_COMPLETE);
            if (err) assert(!r.disk_size && !r.sector[0]);
            else assert(steps == 13 && r.disk_size == bytes && !memcmp(r.sector,"EFI PART",8));
            return err;
        }
        assert(++steps <= RX_IO_MAX_CALLS);
        assert(rx_read_request(&wire,r.session,steps,bytes));
        if (wire.op == RX_DISK_SIZE) {
            wire.result = fault == FAILED_HOST ? -5 : (long long)bytes;
        } else {
            wire.result = pread(fd,wire.data,wire.length,wire.offset);
            assert(wire.result == (long)wire.length);
            if (fault == SHORT_READ) --wire.result;
            if (fault == OLD_REPLY) --wire.sequence;
            if (fault == WRONG_SESSION) ++wire.session;
            if (fault == CHANGED_RANGE) ++wire.offset;
            if (fault == BAD_PROBE && steps == 13) wire.data[0] ^= 1;
            if ((fault == BAD_PRIMARY && steps == 2) ||
                (fault == BAD_BACKUP && steps == 3) ||
                (fault == BAD_TABLE && steps == 5) ||
                (fault == BAD_SECOND_ARRAY && steps == 11)) wire.data[64] ^= 1;
        }
        wire.state = RX_IO_REPLY;
        if (fault == WRONG_PHASE && steps == 2) {
            r.request = RX_REQUEST_CHECK_DISK;
            assert(rx_io_step(&r,&wire) == 58);
            r.request = RX_REQUEST_GPT;
        }
    }
}

int main(int argc,char **argv)
{
    assert(argc==2);
    fd = open(argv[1],O_RDONLY|O_NOFOLLOW);
    struct stat st;
    assert(fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode));
    bytes = st.st_size;
    assert(stream(NONE)==0);
    assert(rx_io_step(&r,&wire)==59);
    assert(stream(SHORT_READ)==51);
    assert(stream(OLD_REPLY)==51);
    assert(stream(WRONG_SESSION)==51);
    assert(stream(WRONG_PHASE)==0);
    assert(stream(CHANGED_RANGE)==51);
    assert(stream(BAD_PRIMARY)==52);
    assert(stream(BAD_BACKUP)==52);
    assert(stream(BAD_TABLE)==56);
    assert(stream(BAD_SECOND_ARRAY)==56);
    assert(stream(FAILED_HOST)==50);
    assert(stream(BAD_PROBE)==63);
    assert(stream(NONE)==0);
    assert(!close(fd));

    wire=(struct rx_io){.version=RX_IO_VERSION, .state=RX_IO_WAIT, .op=RX_DISK_RW,
                        .session=1,.sequence=2,.offset=bytes-512,.length=512};
    assert(rx_read_request(&wire,1,2,bytes));
    assert(!rx_read_request(&wire,1,3,bytes));
    assert(!rx_read_request(&wire,2,2,bytes));
    wire.write=1;
    assert(!rx_read_request(&wire,1,2,bytes));
    wire.write=0;
    wire.offset=UINT64_MAX-511;
    assert(!rx_read_request(&wire,1,2,bytes));
    wire.offset=bytes;
    assert(!rx_read_request(&wire,1,2,bytes));
    wire.offset=0;
    wire.length=2*RX_IO_BYTES;
    assert(!rx_read_request(&wire,1,2,bytes));
    wire.length=512;
    wire.op=RX_DISK_SYNC;
    assert(!rx_read_request(&wire,1,2,bytes));
    assert(!rx_device_request(&wire,1,2));
    wire.length=0;
    assert(rx_read_request(&wire,1,2,bytes));
    wire.op=RX_NET_SEND;
    wire.length=42;
    assert(!rx_read_request(&wire,1,2,bytes));
    assert(rx_device_request(&wire,1,2));
    wire.op=RX_INPUT_READ;
    assert(!rx_device_request(&wire,1,2));
    wire.length=512;
    assert(rx_device_request(&wire,1,2));
    wire.offset=1;
    assert(!rx_device_request(&wire,1,2));
    puts("RX PASS synchronous disk ABI calls=13 GPT=primary+backup short/stale/overflow/write rejected");
    return 0;
}
