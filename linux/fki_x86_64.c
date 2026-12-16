// SPDX-License-Identifier: GPL-2.0-only
/* x86-64 FKI. Host callbacks must arrive on the owning Linux kthread's
 * original stack and address space. No syscall or exception-table hooks. */
#include <linux/cpu.h>
#include <linux/irqflags.h>
#include <linux/log2.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/preempt.h>
#include <linux/spinlock.h>
#include <linux/timekeeping.h>
#include <asm/fpu/api.h>
#include <asm/io.h>
#include "fki.h"
#include "fki_internal.h"
#include "fki_power.h"

#if !defined(CONFIG_X86_64) || PAGE_SHIFT != 12
#error "ryxunx requires x86-64 with 4 KiB pages"
#endif

/* A single active guest. A service can retain references beyond teardown.
 * Use split pages so a mapping only keeps its own pages alive. */
static DEFINE_SPINLOCK(region_lock);
static struct fki_region live;

static struct page *lookup_locked(unsigned long pa)
{
	if (!PAGE_ALIGNED(pa) || pa < live.pa || pa - live.pa >= live.size)
		return NULL;
	return pfn_to_page(PHYS_PFN(pa));
}

struct page *fki_foreign_page(unsigned long pa)
{
	unsigned long flags;
	struct page *page;

	spin_lock_irqsave(&region_lock, flags);
	page = lookup_locked(pa);
	if (page)
		get_page(page);
	spin_unlock_irqrestore(&region_lock, flags);
	return page;
}

int fki_foreign_held(unsigned long pa)
{
	unsigned long flags;
	struct page *page;
	int held;

	spin_lock_irqsave(&region_lock, flags);
	page = lookup_locked(pa);
	held = page ? page_count(page) > 1 : -EFAULT;
	spin_unlock_irqrestore(&region_lock, flags);
	return held;
}

int fki_contig_alloc(unsigned long size, struct fki_region *r)
{
	unsigned long flags;
	void *va;

	if (!size || !r)
		return -EINVAL;
	/* Direct-map device buffer. Never executable. */
	if (size > (PAGE_SIZE << MAX_PAGE_ORDER))
		return -E2BIG;
	size = max(PAGE_SIZE, roundup_pow_of_two(size));
	va = alloc_pages_exact(size, GFP_KERNEL | __GFP_ZERO | __GFP_NOWARN);
	if (!va)
		return -ENOMEM;
	spin_lock_irqsave(&region_lock, flags);
	if (live.va) {
		spin_unlock_irqrestore(&region_lock, flags);
		free_pages_exact(va, size);
		return -EBUSY;
	}
	live = (struct fki_region){ .va = va, .pa = virt_to_phys(va),
				    .size = size, .handle = va };
	*r = live;
	spin_unlock_irqrestore(&region_lock, flags);
	return 0;
}
EXPORT_SYMBOL(fki_contig_alloc);

void fki_contig_free(struct fki_region *r)
{
	unsigned long flags;
	struct fki_region old;

	spin_lock_irqsave(&region_lock, flags);
	if (WARN_ON_ONCE(!r || !live.va || r->handle != live.handle)) {
		spin_unlock_irqrestore(&region_lock, flags);
		return;
	}
	old = live;
	live = (struct fki_region){};
	*r = (struct fki_region){};
	spin_unlock_irqrestore(&region_lock, flags);
	free_pages_exact(old.va, old.size);
}
EXPORT_SYMBOL(fki_contig_free);

unsigned long fki_caps(void)
{
	/* None of ABI v5's EL0/TTBR/PAC/execute-only capabilities apply. */
	return 0;
}
EXPORT_SYMBOL(fki_caps);

int fki_cpu_id(void)
{
	return smp_processor_id();
}
EXPORT_SYMBOL(fki_cpu_id);

fki_u64 fki_counter_frequency(void)
{
	return NSEC_PER_SEC;
}
EXPORT_SYMBOL(fki_counter_frequency);

fki_u64 fki_counter(void)
{
	return ktime_get_raw_fast_ns();
}
EXPORT_SYMBOL(fki_counter);

/* Linux saves the task's xstate. SIMD is caller-clobbered across FKI.
 * The machine layer must save userspace registers before any host call. */
unsigned long fki_enter(const struct fki_pac_keys *foreign,
			struct fki_pac_keys *saved)
{
	unsigned long flags;

	WARN_ON_ONCE(foreign || saved);
	kernel_fpu_begin();
	local_irq_save(flags);
	return flags;
}
EXPORT_SYMBOL(fki_enter);

void fki_leave(unsigned long cookie, const struct fki_pac_keys *saved)
{
	local_irq_restore(cookie);
	kernel_fpu_end();
}
EXPORT_SYMBOL(fki_leave);

void fki_arch_linux_runs(void (*fn)(void *), void *arg)
{
	/* Transfer the preemption disable from kernel_fpu_begin to common
	 * code. Its blocking paths drop and reacquire it around scheduling. */
	lockdep_assert_irqs_disabled();
	preempt_disable();
	kernel_fpu_end();
	fn(arg);
	lockdep_assert_irqs_disabled();
}

void fki_fpsimd_forget(void)
{
	/* Paired with fki_arch_linux_runs by fki_runs_then_forget(). */
	kernel_fpu_begin();
	preempt_enable();
}

int fki_arch_init(void)
{
	int i, j;

	for (i = 0; i < fki_num_cpus(); i++) {
		int cpu = fki_cpu_map(i);

		if (cpu < 0 || cpu >= nr_cpu_ids || !cpu_online(cpu))
			return -EINVAL;
		for (j = 0; j < i; j++)
			if (fki_cpu_map(j) == cpu)
				return -EINVAL;
	}
	pr_info("ryxunx: FKI x86_64 v%d, %d CPUs, 4K pages\n",
		FKI_VERSION, fki_num_cpus());
	return rx_pm_start();
}

static void drain_kicks(void *unused) { }

void fki_arch_exit(void)
{
	rx_pm_stop();
	if (WARN_ON_ONCE(live.va)) {
		struct fki_region r = live;

		fki_contig_free(&r);
	}
	/* Wait for any outstanding remote fki_kick_fn before text is freed. */
	on_each_cpu(drain_kicks, NULL, true);
}
