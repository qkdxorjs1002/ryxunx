// SPDX-License-Identifier: APSL-2.0
/* Native harness for the exact same freestanding objects as the VM. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "io.h"

extern int rx_platform_start(struct rx_boot_record *, struct rx_io *);
static struct rx_io wire;

static int step(struct rx_boot_record *r)
{
    return rx_platform_start(r, &wire);
}

static int disk_step(struct rx_boot_record *r, FILE *disk, int corrupt)
{
    memset(&wire,0,sizeof(wire));
    for (unsigned n=1; n<=RX_IO_MAX_CALLS+1; n++) {
        int result = step(r);
        if (result || wire.state == RX_IO_COMPLETE) return result;
        if (!rx_read_request(&wire,r->session,n,ftell(disk))) return -1;
        if (wire.op == RX_DISK_SIZE) {
            wire.result = ftell(disk);
        } else {
            wire.result = pread(fileno(disk),wire.data,wire.length,wire.offset);
            if (corrupt && wire.offset==512) wire.data[80] ^= 1;
        }
        wire.state = RX_IO_REPLY;
    }
    return -1;
}

#define EXPECT(expr) do { if (!(expr)) { \
    fprintf(stderr, "PE test failed: %s\n", #expr); return 1; \
} } while (0)

int main(int argc, char **argv)
{
    struct rx_boot_record seed, r;
    EXPECT(argc==2 && fread(&seed,sizeof(seed),1,stdin)==1 && getchar()==EOF);
    r=seed;
    EXPECT(!step(&r) && r.request==RX_REQUEST_POWER);
    EXPECT(r.observed_cpus==24 && r.observed_tsc==2000000000ULL);
    EXPECT(step(&r)==7);
    r.frequency=1000000000;
    r.ticks=1;
    r.session=0x8192;
    r.power.percent=101;
    EXPECT(step(&r)==7);
    r.power.percent=-1;
    EXPECT(!step(&r) && r.request==RX_REQUEST_GPT);
    FILE *disk=fopen(argv[1],"rb");
    EXPECT(disk && !fseek(disk,0,SEEK_END));
    EXPECT(disk_step(&r,disk,1)==52 && r.last_usable==0);
    EXPECT(!disk_step(&r,disk,0) && r.request==RX_REQUEST_FINISHED);
    EXPECT(r.last_usable==131038 && step(&r)==8);
    r.request=RX_REQUEST_BATTERY;
    ++r.power.resume_count;
    EXPECT(step(&r)==83);
    --r.power.resume_count;
    r.power.present=1; r.power.charging=1; r.power.online=1;
    r.power.percent=76; r.power.voltage_uv=11850000;
    r.power.charge_uah=3040000; r.power.full_uah=4000000;
    EXPECT(!step(&r) && r.request==RX_REQUEST_FINISHED && r.battery.online==1 &&
           r.battery.current_mah==3040 && r.battery.full_mah==4000);
    r.request=RX_REQUEST_WAKE;
    EXPECT(step(&r)==11);
    for (int cycle=1;cycle<=3;cycle++) {
        r.request=RX_REQUEST_PARK;
        r.session++;
        EXPECT(step(&r)==9);
        r.session--;
        EXPECT(!step(&r) && r.request==RX_REQUEST_PARKED);
        r.request=RX_REQUEST_PARK;
        EXPECT(step(&r)==10);
        r.request=RX_REQUEST_BEGIN;
        EXPECT(step(&r)==8);
        r.request=RX_REQUEST_WAKE;
        EXPECT(step(&r)==11);
        r.power.resume_count++;
        r.ticks+=100;
        EXPECT(!step(&r) && r.request==RX_REQUEST_CHECK_DISK);
        EXPECT(disk_step(&r,disk,1)==52);
        EXPECT(!disk_step(&r,disk,0) && r.request==RX_REQUEST_FINISHED);
        EXPECT(r.wake_count==(unsigned)cycle);
    }
    EXPECT(!fclose(disk));
    puts("RX PASS platform S3 x3 wrong-session duplicate-park stale-epoch invalid-disk");
    r=seed;
    r.version++;
    EXPECT(step(&r)==1);
    r=seed;
    r.length=sizeof(r.tree)+1;
    EXPECT(step(&r)==1);
    r=seed;
    ++r.expected_cpus;
    EXPECT(step(&r)==3);
    r=seed;
    unsigned i;
    for (i=0; i+13<r.length; ++i) {
        if (!memcmp(&r.tree[i],"TSCFrequency",13)) break;
    }
    EXPECT(i+13<r.length);
    r.tree[i]='?';
    EXPECT(step(&r)==2);
    puts("RX PASS XNU SecureDT shared record, version, length, missing key, CPU count, clock, power, GPT CRC, replay");
    return 0;
}
