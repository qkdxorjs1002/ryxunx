// SPDX-License-Identifier: APSL-2.0
/* Native harness for the exact same freestanding objects as the VM. */
#include <stdio.h>
#include <string.h>
#include "fki_boot.h"

extern int rx_platform_start(struct rx_boot_record *);

#define EXPECT(expr) do { if (!(expr)) { \
    fprintf(stderr, "PE test failed: %s\n", #expr); return 1; \
} } while (0)

int main(int argc, char **argv)
{
    struct rx_boot_record seed, r;
    EXPECT(argc==2 && fread(&seed,sizeof(seed),1,stdin)==1 && getchar()==EOF);
    r=seed;
    EXPECT(!rx_platform_start(&r) && r.request==RX_REQUEST_POWER);
    EXPECT(r.observed_cpus==24 && r.observed_tsc==2000000000ULL);
    EXPECT(rx_platform_start(&r)==7);
    r.frequency=1000000000;
    r.ticks=1;
    r.session=0x8192;
    r.power.percent=101;
    EXPECT(rx_platform_start(&r)==7);
    r.power.percent=-1;
    EXPECT(!rx_platform_start(&r) && r.request==RX_REQUEST_GPT);
    EXPECT(rx_platform_start(&r)==5);
    FILE *disk=fopen(argv[1],"rb");
    EXPECT(disk && !fseek(disk,0,SEEK_END));
    r.disk_size=ftell(disk);
    EXPECT(!fseek(disk,512,SEEK_SET) && fread(r.sector,sizeof(r.sector),1,disk)==1);
    EXPECT(!fclose(disk));
    r.sector[80]^=1;
    EXPECT(rx_platform_start(&r)==6 && r.last_usable==0);
    r.sector[80]^=1;
    EXPECT(!rx_platform_start(&r) && r.request==RX_REQUEST_FINISHED);
    EXPECT(r.last_usable==131038 && rx_platform_start(&r)==8);
    r.request=RX_REQUEST_WAKE;
    EXPECT(rx_platform_start(&r)==11);
    for (int cycle=1;cycle<=3;cycle++) {
        r.request=RX_REQUEST_PARK;
        r.session++;
        EXPECT(rx_platform_start(&r)==9);
        r.session--;
        EXPECT(!rx_platform_start(&r) && r.request==RX_REQUEST_PARKED);
        r.request=RX_REQUEST_PARK;
        EXPECT(rx_platform_start(&r)==10);
        r.request=RX_REQUEST_BEGIN;
        EXPECT(rx_platform_start(&r)==8);
        r.request=RX_REQUEST_WAKE;
        EXPECT(rx_platform_start(&r)==11);
        r.power.resume_count++;
        r.ticks+=100;
        EXPECT(!rx_platform_start(&r) && r.request==RX_REQUEST_CHECK_DISK);
        r.sector[60]^=1;
        EXPECT(rx_platform_start(&r)==6);
        r.sector[60]^=1;
        EXPECT(!rx_platform_start(&r) && r.request==RX_REQUEST_FINISHED);
        EXPECT(r.wake_count==(unsigned)cycle);
    }
    puts("RX PASS platform S3 x3 wrong-session duplicate-park stale-epoch invalid-disk");
    r=seed;
    r.version++;
    EXPECT(rx_platform_start(&r)==1);
    r=seed;
    r.length=sizeof(r.tree)+1;
    EXPECT(rx_platform_start(&r)==1);
    r=seed;
    ++r.expected_cpus;
    EXPECT(rx_platform_start(&r)==3);
    r=seed;
    unsigned i;
    for (i=0; i+13<r.length; ++i) {
        if (!memcmp(&r.tree[i],"TSCFrequency",13)) break;
    }
    EXPECT(i+13<r.length);
    r.tree[i]='?';
    EXPECT(rx_platform_start(&r)==2);
    puts("RX PASS XNU SecureDT shared record, version, length, missing key, CPU count, clock, power, GPT CRC, replay");
    return 0;
}
