/* SPDX-License-Identifier: GPL-2.0-only */
/* Both devices are VM-only. The reader permits only discovery. Submission
 * accepts only a self-contained virtgpu command from a privileged test ICD.
 * Neither path executes ioctl in kernel space or accepts a target fd. */
#ifndef RYXUNX_VENUS_HOST_H
#define RYXUNX_VENUS_HOST_H
struct rx_venus_operation {
	struct rx_venus_status report;
	unsigned int length, token;
};
static unsigned long drm_calls, drm_bytes;
module_param(drm_calls, ulong, 0444);
module_param(drm_bytes, ulong, 0444);

static long exchange_venus(void *arg)
{
	struct rx_venus_operation *call = arg;
	unsigned int op = call->length ? RX_REQUEST_SUBMIT : RX_REQUEST_DRM;
	struct rx_world *w = &active;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	struct rx_io *io = w->channel.va + RX_IO_PAGE;
	const unsigned long long session = r->session, wake = r->wake_count;
	unsigned long flags, dirty = 0;
	unsigned int seq = 0;
	long rc = -EPROTO;

	if (!session || !w->rpc || r->request != RX_REQUEST_FINISHED)
		return -EBUSY;
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	w->ctl->mode = 1;
	memset(io, 0, sizeof(*io));
	if (call->length) {
		io->submit.bytes = call->length;
		io->submit.token = call->token;
	}
	r->request = op;
	for (;;) {
		if (visit(w->ctl) || r->session != session || r->wake_count != wake)
			break;
		if (r->request == RX_REQUEST_FINISHED && io->state == RX_IO_COMPLETE) {
			if (!seq || io->sequence != seq || io->session != session ||
			    io->version != RX_IO_VERSION || io->op != RX_HOST_CALL ||
			    io->reserved || io->write)
				break;
			if (call->length) {
				if (seq != 1 || io->submit.bytes != call->length ||
				    io->submit.token != call->token || io->submit.completed != 1 ||
				    io->submit.status > 0 || io->submit.status < -4095)
					break;
				rc = io->submit.status;
				if (!rc) {
					++drm_calls;
					drm_bytes += call->length - sizeof(struct rx_exec_message);
				}
				break;
			}
			if (io->venus.calls != seq ||
			    io->venus.version != RX_VENUS_VERSION || io->venus.reserved ||
			    io->venus.error > 0 || io->venus.error < -4095)
				break;
			if (!io->venus.error && !rx_venus_valid(&io->venus))
				break;
			call->report = io->venus;
			rc = 0;
			break;
		}
		if (r->request != op || !rx_rpc_request(io, session, ++seq) ||
		    seq > RX_VENUS_CALLS)
			break;
		if (call->length && (seq != 1 || io->length != call->length ||
		    io->offset != sizeof(struct rx_exec_header) ||
		    !rx_exec_valid(w->rpc, io->length) ||
		    ((struct rx_exec_message *)w->rpc)->h.client != call->token))
			break;
		/* fki_hostcall copies the request into its own service buffer
		 * before it obtains the reply, so in-place operation is safe. */
		dirty = max_t(unsigned long, dirty, max(io->length, io->offset));
		flags = fki_enter(NULL, NULL);
		io->result = fki_hostcall(w->rpc, io->length, w->rpc, io->offset);
		fki_leave(flags, NULL);
		io->state = RX_IO_REPLY;
	}
	memzero_explicit(io, sizeof(*io));
	if (!call->length)
		memzero_explicit(w->rpc, dirty);
	return rc;
}

static ssize_t venus_read(struct file *file, char __user *buf, size_t size, loff_t *pos)
{
	struct rx_venus_operation call = {};
	long rc;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (size != sizeof(call.report))
		return -EINVAL;
	mutex_lock(&video_lock);
	cpus_read_lock();
	rc = work_on_cpu(cpumask_first(cpu_online_mask), exchange_venus, &call);
	cpus_read_unlock();
	mutex_unlock(&video_lock);
	if (rc)
		return rc;
	return copy_to_user(buf, &call.report, sizeof(call.report)) ? -EFAULT : sizeof(call.report);
}
static const struct file_operations venus_ops = {
	.owner = THIS_MODULE, .open = nonseekable_open, .read = venus_read,
};
static struct miscdevice venus_dev = {
	.minor = MISC_DYNAMIC_MINOR, .name = "ryxunx-venus", .fops = &venus_ops, .mode = 0400,
};

static ssize_t submit_write(struct file *file, const char __user *buf, size_t size, loff_t *pos)
{
	struct rx_venus_operation call = {};
	struct rx_exec_message *p = active.rpc;
	long rc;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (size < sizeof(*p) || size > RX_EXEC_LIMIT)
		return -EMSGSIZE;
	mutex_lock(&video_lock);
	if (copy_from_user(p, buf, size)) {
		rc = -EFAULT;
		goto out;
	}
	if (!rx_exec_valid(p, size)) {
		rc = -EINVAL;
		goto out;
	}
	call.length = size;
	call.token = p->h.client;
	cpus_read_lock();
	rc = work_on_cpu(cpumask_first(cpu_online_mask), exchange_venus, &call);
	cpus_read_unlock();
out:
	memzero_explicit(p, size);
	mutex_unlock(&video_lock);
	return rc ? rc : (ssize_t)size;
}
static const struct file_operations submit_ops = {
	.owner = THIS_MODULE, .open = nonseekable_open, .write = submit_write,
};
static struct miscdevice submit_dev = {
	.minor = MISC_DYNAMIC_MINOR, .name = "ryxunx-submit", .fops = &submit_ops, .mode = 0200,
};
#endif
