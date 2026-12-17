/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_FKI_BOOT_H
#define RYXUNX_FKI_BOOT_H
#include "rx_thread.h"

/* Same guest VAs in every VM run. These are not Linux linear pointers. */
#define RX_CHANNEL 0xffffff0100000000
#define RX_PLATFORM 0xffffff8100100000
#define RX_PLATFORM_TEXT 16384
#define RX_PLATFORM_CONST 4096
#define RX_PLATFORM_DATA 8192
#define RX_PLATFORM_SIZE (RX_PLATFORM_TEXT + RX_PLATFORM_CONST + RX_PLATFORM_DATA)
#define RX_BOOT_SLOT 256
#define RX_BOOT_VERSION 14
#define RX_VIDEO_PA 0x1c000000
#define RX_VIDEO_BYTES (2560 * 1600 * 4)
#ifndef __ASSEMBLY__
#include "fki_power.h"
#include "rx_battery.h"
enum rx_request {
    RX_REQUEST_BEGIN, RX_REQUEST_POWER, RX_REQUEST_GPT, RX_REQUEST_FINISHED,
    RX_REQUEST_PARK, RX_REQUEST_PARKED, RX_REQUEST_WAKE, RX_REQUEST_CHECK_DISK,
    RX_REQUEST_DEVICES, RX_REQUEST_BATTERY, RX_REQUEST_FRAME, RX_REQUEST_CHANNEL,
    RX_REQUEST_DRM, RX_REQUEST_SUBMIT, RX_REQUEST_THREAD_NMI
};
struct rx_boot_record {
    unsigned int version, length;
    unsigned long long expected_abi, expected_cpus, expected_tsc, expected_image;
    unsigned long long observed_abi, observed_cpus, observed_tsc, observed_image;
    unsigned int apic, family, amd, addressable_cores, addressable_threads;
    unsigned int portrait, darwin, parsed_cpus, video_width, video_height;
    unsigned int draw_console, console_frames;
    unsigned int cpu_signature, cpu_subtype, cache_line, xsave_mask;
    unsigned int core_slots, thread_slots;
    unsigned long long darwin_ns, darwin_tsc;
    unsigned long long ram_cookie;
    unsigned int ram_free;
    unsigned int logical_cpu;
    unsigned int request;
    unsigned long long ticks, frequency, disk_size;
    struct fki_power power;
    struct rx_battery battery;
    unsigned long long last_usable;
    unsigned long long session, wake_count;
    struct rx_thread_stats threads;
    unsigned long long nmi_ready, nmi_ack, nmi_cycles;
    unsigned char sector[512];
    unsigned char tree[2048];
};
#endif
#endif
