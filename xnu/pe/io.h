/* SPDX-License-Identifier: APSL-2.0 */
#ifndef RYXUNX_PE_IO_H
#define RYXUNX_PE_IO_H
#include "fki_boot.h"
#include "rx_io.h"

/* A call is either waiting on the host or complete. A protocol error
 * aborts the transaction. Never resume a child on a different CPU. */
int rx_disk_step(struct rx_boot_record *r, struct rx_io *io);
#endif
