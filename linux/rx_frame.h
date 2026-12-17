/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_RX_FRAME_H
#define RYXUNX_RX_FRAME_H
/* Only the test namespace driver imports this in the isolated VM.
 * A single caller owns frame from submission through return. */
long rx_darwin_frame(unsigned int op, void *frame, unsigned int length);
#endif
