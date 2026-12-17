/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_RX_FRAME_HOST_H
#define RYXUNX_RX_FRAME_HOST_H
#include "rx_frame.h"

struct rx_packet {
	void *payload;
	unsigned int operation, length;
};

static unsigned long darwin_tx, darwin_rx, darwin_net_errors;
module_param(darwin_tx, ulong, 0444);
module_param(darwin_rx, ulong, 0444);
module_param(darwin_net_errors, ulong, 0444);

/* The network namespace supplies the IP stack. Exercise precisely one
 * real Darwin driver call per packet. Check the entire frame before
 * accepting it, and discard both copies before releasing the mailbox. */
static long exchange_packet(void *arg)
{
	const struct rx_packet *p = arg;
	struct rx_world *w = &active;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	struct rx_io *io = w->channel.va + RX_IO_PAGE;
	unsigned long long session = r->session, wake = r->wake_count;
	unsigned long flags;
	long rc = -EPROTO, result;
	bool send = p->operation == RX_NET_SEND;

	if (!session || r->request != RX_REQUEST_FINISHED)
		return -EBUSY;
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	w->ctl->mode = 1;
	r->request = RX_REQUEST_FRAME;
	memset(io, 0, sizeof(*io));
	io->frame.op = p->operation;
	io->frame.length = p->length;
	if (send)
		memcpy(io->frame.payload, p->payload, p->length);
	if (visit(w->ctl) || r->session != session || r->wake_count != wake ||
	    r->request != RX_REQUEST_FRAME || !rx_device_request(io, session, 1) ||
	    io->op != p->operation || io->length != p->length ||
	    (send && memcmp(io->data, p->payload, p->length)))
		goto out;
	flags = fki_enter(NULL, NULL);
	result = send ? fki_net_send(io->data, p->length) : fki_net_recv(p->payload, p->length);
	fki_leave(flags, NULL);
	if (!send && result >= 14 && result <= p->length)
		memcpy(io->data, p->payload, result);
	io->result = result;
	io->state = RX_IO_REPLY;
	if (visit(w->ctl) || r->session != session || r->wake_count != wake ||
	    r->request != RX_REQUEST_FINISHED || io->state != RX_IO_COMPLETE ||
	    io->sequence != 1 || io->frame.op != p->operation || io->frame.length != p->length ||
	    result < 0 || result > p->length || io->frame.result != result ||
	    (send && result != p->length) || (!send && result && result < 14) ||
	    memcmp(io->frame.payload, p->payload, result))
		goto out;
	if (send)
		darwin_tx++;
	else if (result)
		darwin_rx++;
	rc = result;
out:
	memzero_explicit(io, sizeof(*io));
	return rc;
}

long rx_darwin_frame(unsigned int op, void *frame, unsigned int length)
{
	struct rx_packet packet = { .payload = frame, .operation = op, .length = length };
	long rc;

	if (!frame || (op != RX_NET_SEND && op != RX_NET_RECV) || length < 14 || length > 1518)
		return -EINVAL;
	mutex_lock(&video_lock);
	cpus_read_lock();
	rc = work_on_cpu(cpumask_first(cpu_online_mask), exchange_packet, &packet);
	cpus_read_unlock();
	if (rc < 0) {
		darwin_net_errors++;
		pr_err_ratelimited("ryxunx: Darwin frame transaction failed (%ld)\n", rc);
	}
	mutex_unlock(&video_lock);
	return rc;
}
EXPORT_SYMBOL_GPL(rx_darwin_frame);
#endif
