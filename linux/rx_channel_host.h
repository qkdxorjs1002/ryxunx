/* SPDX-License-Identifier: GPL-2.0-only */
/* VM-only Battery Service probe. The control device exposes a read-only
 * status record. The actual ATT stream lives on the original FKI channel,
 * separate from this control device, console, and Ethernet. */
#ifndef RYXUNX_RX_CHANNEL_HOST_H
#define RYXUNX_RX_CHANNEL_HOST_H

struct rx_att_call {
	unsigned int command;
	struct rx_att_status report;
};

static atomic_t att_owner = ATOMIC_INIT(0);
static bool channel_bound;
static_assert(RX_CHAN_EVENT == FKI_EVENT_CHAN(RX_CHAN_SLOT));

static long stream_hostcall(struct rx_io *io)
{
	unsigned int op = (unsigned int)io->offset;
	unsigned long flags, in, out;
	long ret = -EPROTO;

	flags = fki_enter(NULL, NULL);
	switch (op) {
	case RX_CHAN_OPEN:
		if (!channel_bound) {
			ret = fki_chan_open(RX_CHAN_SLOT);
			if (!ret)
				channel_bound = true;
		}
		break;
	case RX_CHAN_CLOSE:
		if (channel_bound) {
			fki_chan_close(RX_CHAN_SLOT);
			channel_bound = false;
			ret = 0;
		}
		break;
	case RX_CHAN_WRITE:
		if (channel_bound)
			ret = fki_chan_write(RX_CHAN_SLOT, io->data, io->length);
		break;
	case RX_CHAN_READ:
		if (channel_bound)
			ret = fki_chan_read(RX_CHAN_SLOT, io->data, io->length);
		break;
	case RX_CHAN_STATE:
		if (channel_bound) {
			ret = fki_chan_state(RX_CHAN_SLOT, &in, &out);
			io->att.available = in;
			io->att.room = out;
		}
		break;
	}
	fki_leave(flags, NULL);
	return ret;
}

static long exchange_att(void *arg)
{
	struct rx_att_call *call = arg;
	struct rx_world *w = &active;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	struct rx_io *io = w->channel.va + RX_IO_PAGE;
	const unsigned long long session = r->session, wake = r->wake_count;
	unsigned int seq = 0, events = 0;
	long rc = -EPROTO;

	if (!session || r->request != RX_REQUEST_FINISHED)
		return -EBUSY;
	if (call->command == RX_ATT_RECEIVE) {
		events = fki_events() & RX_CHAN_EVENT;
		if (!events)
			return -EAGAIN;
	}
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	w->ctl->mode = 1;
	memset(io, 0, sizeof(*io));
	io->att.command = call->command;
	io->att.events = events;
	r->request = RX_REQUEST_CHANNEL;
	for (;;) {
		if (visit(w->ctl) || r->session != session || r->wake_count != wake ||
		    io->att.command != call->command || io->att.events != events)
			break;
		if (r->request == RX_REQUEST_FINISHED && io->state == RX_IO_COMPLETE) {
			if (!seq || io->sequence != seq || io->session != session ||
			    io->version != RX_IO_VERSION || io->op != RX_CHAN_CALL ||
			    io->att.reserved || io->reserved || io->write)
				break;
			if (io->att.protocol_error) {
				if (io->att.protocol_error == 87)
					rc = -ENOTCONN;
				else if ((io->att.protocol_error >= 83 && io->att.protocol_error <= 86) ||
					 io->att.protocol_error == 88 || io->att.protocol_error == 90)
					rc = -EBADMSG;
				else if (io->att.protocol_error == 92)
					rc = -EBUSY;
				break;
			}
			if (io->result < 0)
				break;
			call->report = io->att.report;
			if (call->command == RX_ATT_CLOSE) {
				if (channel_bound)
					break;
			} else if (!channel_bound || call->report.version != RX_IO_VERSION ||
				   !call->report.phase || call->report.phase > 4 ||
				   call->report.percent > 100 || call->report.replies > 3 ||
				   call->report.disconnected > 1) {
				break;
			}
			rc = 0;
			break;
		}
		if (r->request != RX_REQUEST_CHANNEL || !rx_stream_request(io, session, ++seq))
			break;
		/* No device or function outside the measured XNU image can be
		 * selected by a reader of the user-facing status record. */
		if ((unsigned int)io->offset == RX_CHAN_OPEN &&
		    (call->command != RX_ATT_BEGIN || seq != 1))
			break;
		io->result = stream_hostcall(io);
		io->state = RX_IO_REPLY;
	}
	memzero_explicit(io, sizeof(*io));
	return rc;
}

/* All PE consumers, including battery work and power callbacks, serialize
 * through the same lock. Never retain a suspended stack across syscalls. */
static int att_call(struct rx_att_call *call)
{
	long rc;

	mutex_lock(&video_lock);
	cpus_read_lock();
	rc = work_on_cpu(cpumask_first(cpu_online_mask), exchange_att, call);
	cpus_read_unlock();
	if (rc < 0 && rc != -EAGAIN && rc != -EBADMSG && rc != -ENOTCONN)
		pr_err_ratelimited("ryxunx: ATT exchange failed op=%u rc=%ld\n", call->command, rc);
	if (channel_bound && (call->command == RX_ATT_CLOSE ||
			      (rc && call->command == RX_ATT_BEGIN))) {
		/* A failed guest must not strand the foreign endpoint. */
		fki_chan_close(RX_CHAN_SLOT);
		channel_bound = false;
	}
	mutex_unlock(&video_lock);
	return (int)rc;
}

static int att_open(struct inode *inode, struct file *file)
{
	struct rx_att_call call = { .command = RX_ATT_BEGIN };
	int rc;

	if (!capable(CAP_SYS_ADMIN) || (file->f_mode & FMODE_WRITE))
		return -EPERM;
	if (atomic_cmpxchg(&att_owner, 0, 1))
		return -EBUSY;
	rc = nonseekable_open(inode, file);
	if (!rc)
		rc = att_call(&call);
	if (rc)
		atomic_set(&att_owner, 0);
	return rc;
}

static ssize_t att_read(struct file *file, char __user *buf, size_t size, loff_t *pos)
{
	struct rx_att_call call = { .command = RX_ATT_RECEIVE };
	int rc;

	if (size != sizeof(call.report))
		return -EINVAL;
	rc = att_call(&call);
	if (rc)
		return rc;
	return copy_to_user(buf, &call.report, sizeof(call.report)) ? -EFAULT : sizeof(call.report);
}

static int att_release(struct inode *inode, struct file *file)
{
	struct rx_att_call call = { .command = RX_ATT_CLOSE };
	int rc = att_call(&call);

	atomic_set(&att_owner, 0);
	return rc;
}

static const struct file_operations att_ops = {
	.owner = THIS_MODULE, .open = att_open, .read = att_read, .release = att_release,
};
static struct miscdevice att_dev = {
	.minor = MISC_DYNAMIC_MINOR, .name = "ryxunx-att", .fops = &att_ops, .mode = 0400,
};
#endif
