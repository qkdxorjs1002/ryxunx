/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_VM_NMI_H
#define RYXUNX_VM_NMI_H
/* One interrupt between two *guest* vCPUs in the disposable VM. The
 * sender uses the virtual APIC only after the receiver entered its
 * private address space and acknowledged the GS switch. */
#include <asm/apic.h>
#include <asm/nmi.h>
#include <linux/completion.h>

struct rx_nmi_probe {
	struct m0_ctl *ctl;
	u64 *started, *ack;
	int target;
	bool sent, done;
	struct completion ready;
	struct work_struct sender;
};
static struct rx_nmi_probe *armed_nmi;
static unsigned int nmi_roundtrips;
module_param(nmi_roundtrips, uint, 0444);

static int notrace rx_nmi_observer(unsigned int event, struct pt_regs *regs)
{
	struct rx_nmi_probe *p = READ_ONCE(armed_nmi);
	struct m0_ctl *c;

	if (!p || !READ_ONCE(p->sent) || event != NMI_LOCAL ||
	    regs->ip != (unsigned long)m0_nmi_resume ||
	    raw_smp_processor_id() != p->target)
		return NMI_DONE;
	c = p->ctl;
	if (!READ_ONCE(*p->started) || READ_ONCE(*p->ack))
		return NMI_DONE;
	if (rdgsbase() == c->lin_gs && __read_cr3() == c->lin_cr3)
		WRITE_ONCE(*p->ack, 1);
	else
		WRITE_ONCE(*p->ack, 2);
	return NMI_HANDLED;
}

static void rx_nmi_send(struct work_struct *work)
{
	struct rx_nmi_probe *p = container_of(work, struct rx_nmi_probe, sender);
	unsigned long until = jiffies + 2 * HZ;

	complete(&p->ready);
	while (!READ_ONCE(p->done) && time_before(jiffies, until)) {
		if (READ_ONCE(*p->started)) {
			unsigned long flags;

			local_irq_save(flags);
			if (smp_processor_id() != p->target && READ_ONCE(*p->started)) {
				WRITE_ONCE(p->sent, true);
				__apic_send_IPI_mask(cpumask_of(p->target), NMI_VECTOR);
			}
			local_irq_restore(flags);
			return;
		}
		usleep_range(75, 200);
	}
}

/* The caller holds cpus_read_lock. Never leave an NMI handler, callback
 * or work item referring to this stack after the probe. */
static long rx_nmi_check(void *arg)
{
	struct rx_world *w = arg;
	struct m0_ctl *c = w->ctl;
	struct rx_nmi_probe p = { .ctl = c, .target = cpumask_first(cpu_online_mask) };
	int peer = cpumask_next(p.target, cpu_online_mask);
	u64 before = c->nmi_bounced;
	int rc;
#if RX_HAS_THREADS
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	struct rx_io *io = w->channel.va + RX_IO_PAGE;
#endif

	if (peer >= nr_cpu_ids)
		return 0;
	if (!boot_cpu_has(X86_FEATURE_APIC) || !tsc_khz)
		return -ENODEV;
	descriptor_tables(c);
	c->for_cr3 = virt_to_phys(w->root);
#if RX_HAS_THREADS
	if (r->request != RX_REQUEST_FINISHED)
		return -EBUSY;
	c->mode = 1;
	memset(io, 0, sizeof(*io));
	r->request = RX_REQUEST_THREAD_NMI;
	p.started = &r->nmi_ready;
	p.ack = &r->nmi_ack;
	r->nmi_cycles = (u64)tsc_khz * 150;
#else
	c->mode = M0_MODE_SPIN;
	c->spin_cycles = (u64)tsc_khz * 150;
	p.started = &c->probe_ready;
	p.ack = &c->probe_ack;
#endif
	*p.started = *p.ack = 0;
	init_completion(&p.ready);
	INIT_WORK(&p.sender, rx_nmi_send);
	rc = register_nmi_handler(NMI_LOCAL, rx_nmi_observer, 0, "ryxunx-vm-probe");
	if (rc)
		return rc;
	WRITE_ONCE(armed_nmi, &p);
	rc = -ETIMEDOUT;
	if (schedule_work_on(peer, &p.sender) && wait_for_completion_timeout(&p.ready, HZ))
		rc = visit(c);
	WRITE_ONCE(p.done, true);
	flush_work(&p.sender);
	WRITE_ONCE(armed_nmi, NULL);
	unregister_nmi_handler(NMI_LOCAL, "ryxunx-vm-probe");
	c->mode = M0_MODE_NOP;
#if RX_HAS_THREADS
	if (!rc && (r->request != RX_REQUEST_FINISHED || io->state != RX_IO_COMPLETE))
		rc = -EPROTO;
#endif
	if (rc || !p.sent || *p.ack != 1 || c->nmi_bounced <= before || *p.started) {
		pr_err("ryxunx: NMI probe failed sent=%u ack=%llu bounced=%llu status=%llu rc=%d\n",
		       p.sent, *p.ack, c->nmi_bounced - before, c->status, rc);
		return -EIO;
	}
	nmi_roundtrips++;
	return 0;
}
#endif
