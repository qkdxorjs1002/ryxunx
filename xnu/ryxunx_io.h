/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_PLATFORM_IO_H
#define RYXUNX_PLATFORM_IO_H
#include <stdint.h>
#include "linux64_abi.h"

/* A fixed entry in the measured guest platform, not a Linux callback.
 * No callback address can be supplied via the mailbox or by a client. */
#define RX_IO_GATE 0xffffff8100103000ULL
#define RX_IO_LIMIT 4096U
typedef int (*rx_io_method)(unsigned int, void *);
uint64_t linux64_disk_size(void);
long linux64_disk_rw(int, void *, unsigned long, unsigned long);
long linux64_disk_sync(void);
long linux64_net_send(const void *, unsigned long);
long linux64_net_recv(void *, unsigned long);
long linux64_input_read(void *, unsigned long);
#endif
