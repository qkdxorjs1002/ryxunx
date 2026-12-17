// SPDX-License-Identifier: APSL-2.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "q35_madt.h"

static uint8_t bytes[65537];
static void word(unsigned at, uint32_t x)
{
    memcpy(bytes+at,&x,4);
}

static void seal(unsigned size)
{
    word(4,size);
    bytes[9]=0;
    unsigned sum=0;
    for (unsigned i=0;i<size;i++) sum+=bytes[i];
    bytes[9]=(uint8_t)(-sum);
}

static void fixture(unsigned n)
{
    memset(bytes,0,sizeof(bytes));
    memcpy(bytes,"APIC",4);
    word(36,0xfee00000);
    bytes[44]=1;bytes[45]=12;
    word(48,0xfec00000);
    for (unsigned i=0;i<n;i++) {
        unsigned off=56+8*i;
        unsigned cpu=n-1-i;
        bytes[off+1]=8;bytes[off+2]=(uint8_t)cpu;
        bytes[off+3]=(uint8_t)(cpu+4*(cpu/8));
        word(off+4,1);
    }
    seal(56+8*n);
}

static int firmware(const char *path, unsigned int expected)
{
    FILE *file=fopen(path,"rb");
    if (!file) return 1;
    size_t n=fread(bytes,1,sizeof(bytes),file);
    int error=ferror(file);
    fclose(file);
    if (!n || n>=sizeof(bytes) || error) return 1;
    struct rx_q35_info result;
    int rc=rx_q35_madt(bytes,(uint32_t)n,0,&result);
    if (rc || result.count!=expected) {
        fprintf(stderr,"RX FAIL Q35 MADT rc=%d enabled=%u expected=%u\n",rc,
                rc ? 0 : result.count,expected);
        return 1;
    }
    printf("RX PASS Q35 MADT enabled=%u ioapics=1\n",result.count);
    return 0;
}

int main(int argc,char **argv)
{
    if (argc==3) return firmware(argv[1],(unsigned int)strtoul(argv[2],NULL,10));
    assert(argc==1);
    struct rx_q35_info tmp;
    fixture(24);
    const unsigned n=56+24*8;
    assert(!rx_q35_madt(bytes,n,0,&tmp) && tmp.count==24);
    for (uint32_t i=0;i<24;i++) assert(tmp.cpu[i].uid==i && tmp.cpu[i].apic==i+4*(i/8));
    assert(!rx_q35_madt(bytes,n,31,&tmp) && tmp.cpu[0].apic==31 && tmp.cpu[1].apic==0);
    for (unsigned i=0;i<n;i++) assert(rx_q35_madt(bytes,i,0,&tmp)<0);
    for (unsigned i=0;i<n;i++) {
        bytes[i]^=1; assert(rx_q35_madt(bytes,n,0,&tmp)<0); bytes[i]^=1;
    }
    assert(rx_q35_madt(bytes,n,255,&tmp)<0);
    const unsigned positions[]={45,57,58,59,48,38};
    for (unsigned i=0;i<sizeof(positions)/sizeof(*positions);i++) {
        fixture(24);
        unsigned pos=positions[i];
        bytes[pos]=(pos==48 || pos==38) ? 1 : 0;
        if (pos==38) word(36,0);
        seal(n);
        assert(rx_q35_madt(bytes,n,0,&tmp)<0);
    }
    fixture(65);
    assert(rx_q35_madt(bytes,56+8*65,0,&tmp)<0);
    fixture(1);
    bytes[64]=9;bytes[65]=16;word(68,5);word(72,1);word(76,900);seal(80);
    assert(!rx_q35_madt(bytes,80,0,&tmp) && tmp.count==2 && tmp.cpu[1].uid==900);
    word(72,0);seal(80);
    assert(!rx_q35_madt(bytes,80,0,&tmp) && tmp.count==1);
    bytes[65]=255;seal(80);
    assert(rx_q35_madt(bytes,80,0,&tmp)<0);
    puts("RX PASS Q35 APIC map, ordering, disabled CPUs, duplicate, checksum and truncation rejection");
}
