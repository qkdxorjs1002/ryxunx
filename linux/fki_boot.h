/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_FKI_BOOT_H
#define RYXUNX_FKI_BOOT_H

/* Same guest VAs in every VM run. These are not Linux linear pointers. */
#define RX_CHANNEL 0xffffff0100000000
#define RX_PLATFORM 0xffffff8100100000
#define RX_PLATFORM_TEXT 4096
#define RX_PLATFORM_CONST 4096
#define RX_PLATFORM_DATA 4096
#define RX_PLATFORM_SIZE (RX_PLATFORM_TEXT + RX_PLATFORM_CONST + RX_PLATFORM_DATA)
#define RX_BOOT_SLOT 256
#define RX_BOOT_VERSION 3
#ifndef __ASSEMBLY__
#include "fki_power.h"
enum rx_request {
    RX_REQUEST_BEGIN, RX_REQUEST_POWER, RX_REQUEST_GPT, RX_REQUEST_FINISHED
};
struct rx_boot_record {
    unsigned int version, length;
    unsigned long long expected_abi, expected_cpus, expected_tsc, expected_image;
    unsigned long long observed_abi, observed_cpus, observed_tsc, observed_image;
    unsigned int apic, family, amd, addressable_cores, addressable_threads;
    unsigned int request;
    unsigned long long ticks, frequency, disk_size;
    struct fki_power power;
    unsigned long long last_usable;
    unsigned char sector[512];
    unsigned char tree[2048];
};
#endif
#endif
