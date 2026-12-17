/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_VM_DEVICE_PROBE_H
#define RYXUNX_VM_DEVICE_PROBE_H

/* Only built into the VM-only test module. A bounded sample from the
 * guest's own VT service triggers one transaction per boot/resume. This
 * endpoint never opens an input node or returns events to userspace. */
static unsigned int device_probes;
module_param(device_probes, uint, 0444);

struct rx_device_sample {
	const u8 *input;
	unsigned int length;
};

static long exercise_devices(void *arg)
{
	struct rx_device_sample *sample = arg;
	struct rx_world *w = &active;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	struct rx_io *io = w->channel.va + RX_IO_PAGE;
	unsigned long long session = r->session;
	unsigned int seq, cursor = 0, sent = 0, received = 0;
	int rc = -EPROTO;

	if (r->request != RX_REQUEST_FINISHED || r->wake_count != device_probes)
		return -EALREADY;
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	w->ctl->mode = 1;
	r->request = RX_REQUEST_DEVICES;
	memset(io, 0, sizeof(*io));
	for (seq = 1; seq <= RX_IO_MAX_CALLS + 1; ++seq) {
		unsigned long cookie;

		if (visit(w->ctl) || r->session != session || r->wake_count != device_probes)
			break;
		if (io->state == RX_IO_COMPLETE) {
			if (io->sequence == seq - 1 && r->request == RX_REQUEST_FINISHED &&
				cursor == sample->length && sent == 1 && received) {
				++device_probes;
				rc = 0;
			}
			break;
		}
		if (r->request != RX_REQUEST_DEVICES || !rx_device_request(io, session, seq))
			break;
		switch (io->op) {
		case RX_INPUT_READ: {
			unsigned int n = min_t(unsigned int, sample->length - cursor, io->length);

			memcpy(io->data, sample->input + cursor, n);
			cursor += n;
			io->result = n;
			break;
		}
		case RX_NET_SEND:
			if (sent || cursor != sample->length)
				goto out;
			cookie = fki_enter(NULL, NULL);
			io->result = fki_net_send(io->data, io->length);
			fki_leave(cookie, NULL);
			if (io->result == io->length)
				++sent;
			break;
		case RX_NET_RECV:
			if (!sent)
				goto out;
			cookie = fki_enter(NULL, NULL);
			io->result = fki_net_recv(io->data, io->length);
			fki_leave(cookie, NULL);
			if (io->result > 0)
				++received;
			else if (!io->result)
				usleep_range(1000, 2000);
			break;
		default:
			goto out;
		}
		io->state = RX_IO_REPLY;
	}
out:
	if (rc)
		pr_err("ryxunx: device transaction failed step=%u status=%llu vector=%llu\n",
			   seq, w->ctl->status, w->ctl->fault_vec);
	memzero_explicit(io, sizeof(*io));
	return rc;
}

static ssize_t device_sample_write(struct file *file, const char __user *buf,
								   size_t length, loff_t *pos)
{
	struct rx_device_sample sample;
	long rc;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!length || (length & 7) || length > RX_IO_BYTES)
		return -EINVAL;
	sample.input = memdup_user(buf, length);
	if (IS_ERR(sample.input))
		return PTR_ERR(sample.input);
	sample.length = length;
	mutex_lock(&video_lock);
	cpus_read_lock();
	rc = work_on_cpu(cpumask_first(cpu_online_mask), exercise_devices, &sample);
	cpus_read_unlock();
	mutex_unlock(&video_lock);
	kfree_sensitive(sample.input);
	if (rc)
		return rc;
	return length;
}

static const struct file_operations device_sample_ops = {
	.owner = THIS_MODULE,
	.open = nonseekable_open,
	.write = device_sample_write,
};
static struct miscdevice device_sample_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ryxunx-vm-input",
	.fops = &device_sample_ops,
	.mode = 0200,
};
#endif
