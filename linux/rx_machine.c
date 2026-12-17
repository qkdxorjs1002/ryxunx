// SPDX-License-Identifier: GPL-2.0-only
/*
 * Test the x86_64 FKI address-space boundary inside the ryxunx VM.
 * Switch layout and descriptor handling adapted from David-Birk,
 * xnulinux-x86/m0/stage1 (2026, GPL-2.0-only), pinned by tools/world.sh.
 *
 * This cooperative kernel transition is not a security boundary. Execution
 * begins at the built-in routine from rx_foreign.inc. Only a build bound
 * to a measured public kernel can enter that kernel's PE functions.
 * No user-supplied entry points or Linux pointers.
 */
#include <linux/cpu.h>
#include <linux/capability.h>
#include <linux/delay.h>
#include <linux/dmi.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/random.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <crypto/sha2.h>
#include <asm/desc.h>
#include <asm/fsgsbase.h>
#include <asm/nospec-branch.h>
#include <asm/processor.h>
#include <asm/traps.h>
#include <asm/tsc.h>
#include <asm/tlbflush.h>
#include "fki.h"
#include "fki_image.h"
#include "m0.h"
#include "pe_hash.h"
#include "rx_linked.h"
#include "rx_tree.h"
#include "rx_io.h"
#include "rx_battery_convert.h"

#define RX_FIXTURE 0xffffff8000100000UL
#define RX_RO (_PAGE_PRESENT | _PAGE_ACCESSED)
#define RX_DATA (RX_RO | _PAGE_NX)
#define RX_WRITE (RX_DATA | _PAGE_RW | _PAGE_DIRTY)

struct rx_mailbox {
	u64 sequence, address, result, ack, observed_cr3;
};

struct rx_world {
	struct m0_ctl *ctl;
	struct page *region;
	struct fki_region channel;
	struct fki_image_view image;
	void *platform;
	void *private_data, *video;
	void *ram, *rpc;
	u64 ram_cookie;
	void *dt_page;
	u64 *dt_pte;
#if RX_HAS_THREADS
	void *stack_settings, *worker_stack;
	u64 *stack_pte;
#endif
	struct list_head tables;
	u64 *root;
	bool five;
};

static struct rx_world active;
#if RX_HAS_THREADS
static unsigned long thread_jobs, thread_waits, thread_switches;
module_param(thread_jobs, ulong, 0444);
module_param(thread_waits, ulong, 0444);
module_param(thread_switches, ulong, 0444);
static bool thread_operation(unsigned int op)
{
	return op == RX_REQUEST_GPT || op == RX_REQUEST_CHECK_DISK ||
	       op == RX_REQUEST_DEVICES || op == RX_REQUEST_FRAME ||
	       op == RX_REQUEST_CHANNEL || op == RX_REQUEST_DRM ||
	       op == RX_REQUEST_SUBMIT || op == RX_REQUEST_THREAD_NMI;
}
#endif
static unsigned long pages;
module_param(pages, ulong, 0444);
static unsigned long switches;
module_param(switches, ulong, 0444);
static unsigned long storage_calls, storage_probes;
module_param(storage_calls, ulong, 0444);
module_param(storage_probes, ulong, 0444);
static unsigned long platform_cpus;
module_param(platform_cpus, ulong, 0444);
static unsigned long visited_cpus;
module_param(visited_cpus, ulong, 0444);
static unsigned int amd_family;
module_param(amd_family, uint, 0444);
static unsigned long last_usable;
module_param(last_usable, ulong, 0444);
static int pack_percent = -1;
module_param(pack_percent, int, 0444);
static int ac_online = -1, pack_charging = -1, pack_uv = -1;
module_param(ac_online, int, 0444);
module_param(pack_charging, int, 0444);
module_param(pack_uv, int, 0444);
static int pack_mah = -1, pack_full_mah = -1, pack_ma, pack_source;
module_param(pack_mah, int, 0444);
module_param(pack_full_mah, int, 0444);
module_param(pack_ma, int, 0444);
module_param(pack_source, int, 0444);
static unsigned int pack_updates, pack_failures;
module_param(pack_updates, uint, 0444);
module_param(pack_failures, uint, 0444);

static int record_pack(const struct rx_boot_record *r)
{
	const struct fki_power *p = &r->power;
	struct rx_battery expected = rx_convert_battery(p);

	if (!rx_battery_valid(&r->battery) || memcmp(&expected, &r->battery, sizeof(expected)))
		return -EPROTO;
	pack_mah = r->battery.current_mah;
	pack_full_mah = r->battery.full_mah;
	pack_ma = r->battery.amperage_ma;
	pack_source = r->battery.capacity_source;
	pack_percent = p->percent;
	ac_online = p->online;
	pack_charging = p->charging;
	pack_uv = p->voltage_uv;
	return 0;
}
static bool portrait;
module_param(portrait, bool, 0444);
static unsigned int linked_major;
module_param(linked_major, uint, 0444);
#if RX_HAS_MACHINE
static unsigned int darwin_cpus, clock_checks, darwin_mask, darwin_slots;
static unsigned long darwin_ns, darwin_tsc;
module_param(darwin_cpus, uint, 0444);
module_param(clock_checks, uint, 0444);
module_param(darwin_mask, uint, 0444);
module_param(darwin_slots, uint, 0444);
module_param(darwin_ns, ulong, 0444);
module_param(darwin_tsc, ulong, 0444);
#endif

static int map(struct rx_world *w, unsigned long va, u64 pa, u64 prot);
#if RX_HAS_LOCAL
static unsigned long gs_visits, gs_faults, gs_checks;
module_param(gs_visits, ulong, 0444);
module_param(gs_faults, ulong, 0444);
module_param(gs_checks, ulong, 0444);
#endif
#if RX_HAS_MEMORY
#include "rx_ram.h"
#endif

/* fki_image_publish remains immutable. Only the world sees a private
 * copy of the development kernel's mutable data. All other build modes
 * retain the original read-only, non-executable staging contract. */
static int prepare_image(struct rx_world *w)
{
#if RX_LINKED
	static const u8 expected[SHA256_DIGEST_SIZE] = RX_STAGED_SHA256;
	u8 measured[SHA256_DIGEST_SIZE];

	if (!w->image.lease || w->image.low != RX_XNU_LOW || w->image.bytes != RX_XNU_BYTES)
		return -EKEYREJECTED;
	sha256(w->image.base, w->image.bytes, measured);
	if (memcmp(expected, measured, sizeof(expected)))
		return -EKEYREJECTED;
	w->private_data = vmalloc(RX_XNU_RW_END - RX_XNU_RW);
	w->dt_page = vmalloc(PAGE_SIZE);
	w->video = vzalloc(RX_VIDEO_BYTES);
	if (!w->private_data || !w->dt_page || !w->video)
		return -ENOMEM;
	memcpy(w->dt_page, w->image.base + (RX_XNU_LATE - RX_XNU_LOW), PAGE_SIZE);
	memcpy(w->private_data, w->image.base + (RX_XNU_RW - RX_XNU_LOW),
	       RX_XNU_RW_END - RX_XNU_RW);
#if RX_HAS_THREADS
	w->stack_settings = vmalloc(PAGE_SIZE);
	w->worker_stack = vzalloc(RX_THREAD_BYTES);
	if (!w->stack_settings || !w->worker_stack)
		return -ENOMEM;
	memcpy(w->stack_settings, w->image.base + (RX_XNU_STACK_PAGE - RX_XNU_LOW), PAGE_SIZE);
#endif
#if RX_HAS_MEMORY
	return ram_prepare(w);
#endif
#endif
	return 0;
}

static const void *image_page(struct rx_world *w, unsigned long off)
{
#if RX_LINKED
	unsigned long addr = w->image.low + off;

	if (addr == RX_XNU_LATE)
		return w->dt_page;
#if RX_HAS_THREADS
	if (addr == RX_XNU_STACK_PAGE)
		return w->stack_settings;
#endif
	if (addr >= RX_XNU_RW && addr < RX_XNU_RW_END)
		return w->private_data + (addr - RX_XNU_RW);
#endif
	return w->image.base + off;
}

static u64 *table_alloc(struct rx_world *w)
{
	struct page *p = alloc_page(GFP_KERNEL | __GFP_ZERO);

	if (!p)
		return NULL;
	list_add(&p->lru, &w->tables);
	return page_address(p);
}

static int map(struct rx_world *w, unsigned long va, u64 pa, u64 prot)
{
	int level;
	u64 *slot, *child, *pt = w->root;

	if (!PAGE_ALIGNED(va | pa) || (pa & ~PTE_PFN_MASK) ||
	    ((prot & _PAGE_RW) && !(prot & _PAGE_NX)))
		return -EINVAL;
	for (level = w->five ? 4 : 3; level; --level) {
		slot = &pt[(va >> (12 + level * 9)) & 511];
		if (!*slot) {
			child = table_alloc(w);
			if (!child)
				return -ENOMEM;
			*slot = virt_to_phys(child) | RX_RO | _PAGE_RW;
		}
		pt = phys_to_virt(*slot & PTE_PFN_MASK);
	}
	slot = &pt[(va >> PAGE_SHIFT) & 511];
	if (*slot)
		return -EEXIST;
	*slot = pa | prot;
#if RX_LINKED
	if (va == RX_XNU_LATE)
		w->dt_pte = slot;
#if RX_HAS_THREADS
	if (va == RX_XNU_STACK_PAGE)
		w->stack_pte = slot;
#endif
#endif
	return 0;
}

static int build_space(struct rx_world *w)
{
	struct module_memory *text = &THIS_MODULE->mem[MOD_TEXT];
	unsigned long addr, i;
	int rc;

	w->five = pgtable_l5_enabled();
	w->root = table_alloc(w);
	w->region = alloc_pages(GFP_KERNEL | __GFP_ZERO, M0_REGION_ORDER);
	if (!w->region || !w->root)
		return -ENOMEM;
	w->ctl = page_address(w->region);
	if (!IS_ALIGNED((unsigned long)w->ctl, M0_REGION_SIZE))
		return -EINVAL;
	/* Control, descriptor and exception stack pages, then a guard page. */
	for (i = 0; i < M0_REGION_SIZE - PAGE_SIZE; i += PAGE_SIZE) {
		addr = (unsigned long)w->ctl + i;
		rc = map(w, addr, virt_to_phys((void *)addr), RX_WRITE);
		if (rc)
			return rc;
	}
	for (i = 0; i < text->size; i += PAGE_SIZE) {
		addr = (unsigned long)text->base + i;
		rc = map(w, addr, PFN_PHYS(vmalloc_to_pfn((void *)addr)), RX_RO);
		if (rc)
			return rc;
	}
#ifdef CONFIG_MITIGATION_RETPOLINE
	/* The kernel's CALL_NOSPEC target runs before the guest entry. */
	addr = (unsigned long)__x86_indirect_thunk_rax & PAGE_MASK;
	rc = map(w, addr, __pa_symbol(__x86_indirect_thunk_rax) & PAGE_MASK, RX_RO);
	if (rc)
		return rc;
#endif
	for (i = 0; i < RX_PLATFORM_SIZE; i += PAGE_SIZE) {
		unsigned long pfn = vmalloc_to_pfn(w->platform + i);

		u64 access = i < RX_PLATFORM_TEXT ? RX_RO :
			     i < RX_PLATFORM_TEXT + RX_PLATFORM_CONST ? RX_DATA : RX_WRITE;

		rc = map(w, RX_PLATFORM + i, PFN_PHYS(pfn), access);
		if (rc)
			return rc;
	}
	BUILD_BUG_ON(RX_IO_PAGE != PAGE_SIZE);
	for (i = 0; i < (1 + RX_IO_PAGES) * PAGE_SIZE; i += PAGE_SIZE) {
		rc = map(w, RX_CHANNEL + i, w->channel.pa + i, RX_WRITE);
		if (rc)
			return rc;
	}
	if (!w->image.bytes || !PAGE_ALIGNED(w->image.bytes))
		return -EINVAL;
#if RX_LINKED
	rc = map(w, RX_XNU_TREE_ALIAS, w->channel.pa, RX_DATA);
	if (rc)
		return rc;
#if RX_HAS_MEMORY
	rc = ram_map(w);
	if (rc)
		return rc;
#endif
#if RX_HAS_HOSTCALL
	BUILD_BUG_ON(RX_RPC_BYTES % PAGE_SIZE);
	w->rpc = vzalloc(RX_RPC_BYTES);
	if (!w->rpc)
		return -ENOMEM;
	for (i = 0; i < RX_RPC_BYTES; i += PAGE_SIZE) {
		rc = map(w, RX_RPC_BASE + i, PFN_PHYS(vmalloc_to_pfn(w->rpc + i)), RX_WRITE);
		if (rc)
			return rc;
	}
#endif
#if RX_HAS_THREADS
	/* Only this interval is mapped. Both neighboring guard pages stay
	 * absent, and the stack is never executable in the foreign space. */
	BUILD_BUG_ON(M0_REGION_SIZE != RX_THREAD_HOST_MASK + 1);
	BUILD_BUG_ON(M0_OFF_STACK != RX_THREAD_HOST_END);
	BUILD_BUG_ON(RX_THREAD_BYTES % PAGE_SIZE);
	for (i = 0; i < RX_THREAD_BYTES; i += PAGE_SIZE) {
		rc = map(w, RX_THREAD_BASE + i, PFN_PHYS(vmalloc_to_pfn(w->worker_stack + i)), RX_WRITE);
		if (rc)
			return rc;
	}
#endif
	for (i = 0; i < RX_VIDEO_BYTES; i += PAGE_SIZE) {
		unsigned long pfn = vmalloc_to_pfn(w->video + i);

		rc = map(w, (0xffffff8000000000UL | RX_VIDEO_PA) + i,
			 PFN_PHYS(pfn), RX_WRITE);
		if (rc)
			return rc;
	}
#endif
	for (i = 0; i < w->image.bytes; i += PAGE_SIZE) {
		unsigned long pfn = vmalloc_to_pfn(image_page(w, i));
		u64 prot = RX_DATA;

		addr = w->image.low + i;
#if RX_LINKED
		if ((addr >= RX_XNU_CODE && addr < RX_XNU_CODE_END) ||
		    (addr >= RX_XNU_HIB && addr < RX_XNU_HIB_END))
			prot = RX_RO;
		if ((addr >= RX_XNU_RW && addr < RX_XNU_RW_END) || addr == RX_XNU_LATE)
			prot = RX_WRITE;
#if RX_HAS_THREADS
		if (addr == RX_XNU_STACK_PAGE)
			prot = RX_WRITE;
#endif
#endif
		rc = map(w, addr, PFN_PHYS(pfn), prot);
		if (rc)
			return rc;
	}
	return 0;
}

/* The guest platform is built from the pinned XNU source. The input path
 * and digest are fixed at build time. The separate kernel collection is
 * always data and can never be used in place of the PE program. */
static int load_platform(struct rx_world *w)
{
	static const u8 expected[SHA256_DIGEST_SIZE] = RX_PE_SHA256;
	u8 measured[SHA256_DIGEST_SIZE];
	const void *file;
	unsigned long bytes;
	void *ref;
	int rc;

	BUILD_BUG_ON(RX_PE_BYTES > RX_PLATFORM_SIZE);
	rc = fki_blob_get("ryxunx/platform", &file, &bytes, &ref);
	if (rc)
		return rc;
	if (bytes != RX_PE_BYTES) {
		rc = -EKEYREJECTED;
		goto out;
	}
	w->platform = vzalloc(RX_PLATFORM_SIZE);
	if (!w->platform) {
		rc = -ENOMEM;
		goto out;
	}
	memcpy(w->platform, file, bytes);
	sha256(w->platform, bytes, measured);
	if (memcmp(expected, measured, sizeof(measured)))
		rc = -EKEYREJECTED;
out:
	fki_blob_put(ref);
	return rc;
}

static void descriptor_tables(struct m0_ctl *c)
{
	u8 *base = (u8 *)c;
	struct x86_hw_tss *tss = (void *)(base + M0_OFF_TSS);
	struct desc_ptr gdtr = { .size = 255, .address = (unsigned long)base + M0_OFF_GDT };
	struct desc_ptr idtr = { .size = PAGE_SIZE - 1, .address = (unsigned long)base + M0_OFF_IDT };
	struct desc_ptr native;
	struct ldttss_desc *tr = (void *)(base + M0_OFF_GDT + M0_TR);
	gate_desc *idt = (void *)(base + M0_OFF_IDT);
	unsigned long addr = (unsigned long)tss;
	int i;

	native_store_gdt(&native);
	memcpy(base + M0_OFF_GDT, (void *)native.address, min_t(unsigned int, native.size + 1, 256));
	memset(tr, 0, sizeof(*tr));
	tr->limit0 = sizeof(*tss) - 1;
	tr->base0 = addr;
	tr->base1 = addr >> 16;
	tr->base2 = addr >> 24;
	tr->base3 = addr >> 32;
	tr->type = DESC_TSS;
	tr->p = 1;
	tss->sp0 = (unsigned long)base + M0_OFF_STACK;
	tss->ist[0] = (unsigned long)base + M0_OFF_NMI;
	tss->ist[1] = tss->ist[2] = (unsigned long)base + M0_OFF_DF;
	tss->io_bitmap_base = sizeof(*tss);
	for (i = 0; i < 256; ++i) {
		int ist = i == X86_TRAP_NMI ? 1 : i == X86_TRAP_DF ? 2 : i == X86_TRAP_MC ? 3 : 0;
		void *handler = i == X86_TRAP_NMI ? m0_nmi_entry : m0_stubs + 16 * i;

		pack_gate(&idt[i], GATE_INTERRUPT, (unsigned long)handler, 0, ist, __KERNEL_CS);
	}
	memcpy(c->for_gdtr, &gdtr, sizeof(gdtr));
	memcpy(c->for_idtr, &idtr, sizeof(idtr));
	c->for_stack_top = tss->sp0;
#if RX_HAS_THREADS
	/* The last bytes of the bootstrap stack hold XNU's saved state.
	 * Entry frames, including the call to rx_platform_start, stay below. */
	c->for_stack_top -= RX_THREAD_RESERVE;
#endif
	*(u64 *)(base + M0_OFF_MBOX) = RX_CHANNEL;
}

static int visit(struct m0_ctl *c)
{
	struct desc_ptr gdtr, idtr, after;
	unsigned long flags, saved_cr2;
	u64 status;
	int rc = 0, cpu, tr;
#if RX_HAS_THREADS
	struct rx_boot_record *r = active.channel.va + RX_BOOT_SLOT;
	struct rx_io *io = active.channel.va + RX_IO_PAGE;
	bool transaction = c->mode == 1 && thread_operation(r->request);
	bool fresh = io->state == RX_IO_IDLE;
#endif
#if RX_HAS_LOCAL
	unsigned long linux_base;
#endif

	flags = fki_enter(NULL, NULL);
	cpu = fki_cpu_id();
	store_tr(tr);
	if (tr != M0_TR) {
		rc = -EINVAL;
		goto out;
	}
#if RX_HAS_LOCAL
	if (cpu >= RX_XNU_CPU_COUNT || !cpu_feature_enabled(X86_FEATURE_FSGSBASE) ||
	    !(__read_cr4() & X86_CR4_FSGSBASE)) {
		rc = -ENODEV;
		goto out;
	}
	linux_base = rdgsbase();
	c->lin_gs = linux_base;
	c->for_gs = RX_XNU_scdatas + cpu * RX_XNU_CPU_STRIDE;
	c->expected_ud = 0;
#endif
	saved_cr2 = read_cr2();
	c->lin_cr3 = __read_cr3();
	native_store_gdt(&gdtr);
	store_idt(&idtr);
	memcpy(c->lin_gdtr, &gdtr, sizeof(gdtr));
	memcpy(c->lin_idtr, &idtr, sizeof(idtr));
	c->lin_gdt_rw = (unsigned long)get_cpu_gdt_rw(cpu);
	after = gdtr;
	after.address = c->lin_gdt_rw;
	memcpy(c->lin_gdtr_rw, &after, sizeof(after));
	c->lin_nmi_top = per_cpu(cpu_tss_rw, cpu).x86_tss.ist[IST_INDEX_NMI];
	c->lin_nmi_entry = gate_offset((gate_desc *)idtr.address + X86_TRAP_NMI);
	status = m0_world_enter(c);
#if RX_HAS_LOCAL
	if (unlikely(rdgsbase() != linux_base)) {
		wrgsbase(linux_base);
		rc = -EIO;
	} else {
		gs_visits++;
	}
	if (c->mode == M0_MODE_UD) {
		if (status == (0x100 | X86_TRAP_UD) && c->fault_vec == X86_TRAP_UD &&
		    c->expected_ud && c->fault_rip == c->expected_ud && !rc) {
			gs_faults++;
			status = c->status = c->fault_vec = c->fault_rip = 0;
		} else {
			rc = -EIO;
		}
	}
#endif
	write_cr2(saved_cr2);
	native_store_gdt(&after);
	if (memcmp(&after, &gdtr, sizeof(after)))
		rc = -EIO;
	store_idt(&after);
	store_tr(tr);
	if (status || c->nmi_unexpected || tr != M0_TR || __read_cr3() != c->lin_cr3 ||
	    memcmp(&after, &idtr, sizeof(after)) || !irqs_disabled())
		rc = -EIO;
#if RX_HAS_THREADS
	if (transaction && !rc) {
		bool waiting = io->state == RX_IO_WAIT;

		if ((!waiting && io->state != RX_IO_COMPLETE) ||
		    !rx_thread_progress(&r->threads, cpu, thread_jobs, thread_waits,
					thread_switches, fresh, waiting)) {
			rc = -EPROTO;
		} else {
			thread_jobs = r->threads.starts;
			thread_waits = r->threads.yields;
			thread_switches = r->threads.switches;
		}
	}
#endif
out:
	fki_leave(flags, NULL);
	return rc;
}

#if RX_HAS_LOCAL
#include "rx_nmi.h"
#endif

static int serve_disk(struct rx_world *w, struct rx_boot_record *r)
{
	struct rx_io *io = w->channel.va + RX_IO_PAGE;
	unsigned long long session = r->session;
	unsigned int i, phase = r->request;
	unsigned long cookie;
	fki_u64 bytes;
	int rc = -EPROTO;
	void *file;

	if ((phase != RX_REQUEST_GPT && phase != RX_REQUEST_CHECK_DISK) || !session)
		return -EPROTO;
	/* This VM exposes a dedicated, disposable read-only NVMe namespace.
	 * A guest request can neither open a file nor change the target. */
	file = fki_file_open("/dev/nvme0n1", 0, &bytes);
	if (!file)
		return -ENODEV;
	memset(io, 0, sizeof(*io));
	for (i = 1; i <= RX_IO_MAX_CALLS + 1; ++i) {
		if (visit(w->ctl) || r->session != session)
			break;
		if (io->state == RX_IO_COMPLETE) {
			if (i >= 4 && r->request == RX_REQUEST_FINISHED &&
			    r->disk_size == bytes && io->sequence == i - 1) {
				storage_probes++;
				rc = 0;
			}
			break;
		}
		if (r->request != phase || !rx_read_request(io, session, i, bytes))
			break;
		if (io->op == RX_DISK_SIZE) {
			io->result = bytes;
		} else {
			cookie = fki_enter(NULL, NULL);
			if (io->op == RX_DISK_SYNC)
				io->result = fki_file_sync(file);
			else
				io->result = fki_file_rw(file, 0, io->data, io->length, io->offset);
			fki_leave(cookie, NULL);
		}
		io->state = RX_IO_REPLY;
		storage_calls++;
	}
	if (rc)
		pr_err("ryxunx: disk transaction failed step=%u status=%llu vector=%llu\n",
		       i, w->ctl->status, w->ctl->fault_vec);
	fki_file_close(file);
#if RX_HAS_MEMORY
	if (!rc) {
		rc = ram_verify(w, r);
		if (rc)
			pr_err("ryxunx: Darwin RAM validation failed (%d)\n", rc);
	}
#endif
	return rc;
}

#if RX_LINKED
/* SecureDTInit populates four SECURITY_READ_ONLY_LATE fields. Check
 * the entire private page against the original plus only those writes.
 * This world is inactive, not global, and reloaded with a flushing CR3
 * on every subsequent visit. */
static int lock_tree_page(struct rx_world *w, const struct rx_boot_record *r)
{
	u64 tree = RX_XNU_TREE_ALIAS + RX_BOOT_SLOT + offsetof(struct rx_boot_record, tree);
	void *expected;
	int rc = 0;

	if (!w->dt_pte || !(*w->dt_pte & _PAGE_RW))
		return -EINVAL;
	WRITE_ONCE(*w->dt_pte, (*w->dt_pte & PTE_PFN_MASK) | RX_DATA);
	expected = kmemdup(w->image.base + (RX_XNU_LATE - RX_XNU_LOW), PAGE_SIZE, GFP_KERNEL);
	if (!expected)
		return -ENOMEM;
	*(u64 *)(expected + (RX_XNU_DTRootNode - RX_XNU_LATE)) = tree;
	*(u64 *)(expected + (RX_XNU_DTSize - RX_XNU_LATE)) = r->length;
	*(u64 *)(expected + (RX_XNU_DTEnd - RX_XNU_LATE)) = tree + r->length;
	*(u32 *)(expected + (RX_XNU_DTInitialized - RX_XNU_LATE)) = 1;
	if (memcmp(expected, w->dt_page, PAGE_SIZE))
		rc = -EIO;
#if RX_HAS_THREADS
	if (!w->stack_pte || !(*w->stack_pte & _PAGE_RW)) {
		rc = -EINVAL;
	} else {
		WRITE_ONCE(*w->stack_pte, (*w->stack_pte & PTE_PFN_MASK) | RX_DATA);
		memcpy(expected, w->image.base + (RX_XNU_STACK_PAGE - RX_XNU_LOW), PAGE_SIZE);
		*(u64 *)(expected + (RX_XNU_kernel_stack_size - RX_XNU_STACK_PAGE)) = RX_THREAD_BYTES;
		if (memcmp(expected, w->stack_settings, PAGE_SIZE))
			rc = -EIO;
	}
#endif
	kfree(expected);
	return rc;
}
#endif

#if RX_HAS_MACHINE
/* Compare XNU's own cache, package and fixed-point clock results against
 * the current FKI thread. A 32.32 conversion drops less than one unit in
 * its multiplier, plus less than one tick in the final product. */
static int check_machine(const struct rx_boot_record *r, bool boot)
{
	unsigned int a, b, c, d, slots, smt, mask = 0;
	unsigned int cpu = smp_processor_id();
	u64 hz = (u64)tsc_khz * 1000;
	u64 error_ns = (hz >> 32) + 1;
	u64 error_ticks = (hz / NSEC_PER_SEC + 1) * (error_ns + 1) + 1;

	if (cpu_data(cpu).x86_vendor != X86_VENDOR_AMD || r->family != 0x1a ||
	    r->apic != cpu_data(cpu).topo.apicid || r->cpu_signature != cpuid_eax(1) ||
	    r->cache_line != cpu_data(cpu).x86_clflush_size ||
	    /* CPU_SUBTYPE_X86_ARCH1 or CPU_SUBTYPE_X86_64_H. */
	    (r->cpu_subtype != 4 && r->cpu_subtype != 8))
		return -EPROTO;
	cpuid(0x80000008, &a, &b, &c, &d);
	slots = (c >> 12) & 15;
	slots = slots ? 1U << slots : roundup_pow_of_two((c & 255) + 1);
	if (r->addressable_threads != (c & 255) + 1 || r->thread_slots != slots)
		return -EPROTO;
	cpuid(0x8000001e, &a, &b, &c, &d);
	smt = 1 + ((b >> 8) & 255);
	if (r->addressable_cores * smt != r->addressable_threads ||
	    r->core_slots * smt != slots)
		return -EPROTO;
	cpuid_count(7, 0, &a, &b, &c, &d);
	if (b & BIT(16)) {
		cpuid_count(0xd, 5, &a, &mask, &c, &d);
		if (a != 64 || !mask)
			return -EPROTO;
	}
	if (r->xsave_mask != mask || r->observed_tsc != hz ||
	    r->frequency != NSEC_PER_SEC || r->darwin_ns > NSEC_PER_SEC ||
	    NSEC_PER_SEC - r->darwin_ns > error_ns ||
	    r->darwin_tsc > hz + error_ticks || r->darwin_tsc < hz - error_ticks)
		return -ERANGE;
	if (clock_checks && (r->darwin_ns != darwin_ns || r->darwin_tsc != darwin_tsc ||
			     mask != darwin_mask || slots != darwin_slots))
		return -ESTALE;
	darwin_ns = r->darwin_ns;
	darwin_tsc = r->darwin_tsc;
	darwin_slots = slots;
	darwin_mask = mask;
	clock_checks++;
	if (boot)
		darwin_cpus++;
	return 0;
}
#endif

static long verify_platform(void *arg)
{
	struct rx_world *w = arg;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	unsigned int cpu = smp_processor_id();

	BUILD_BUG_ON(RX_BOOT_SLOT + sizeof(*r) > PAGE_SIZE);
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	memset(r, 0, sizeof(*r));
#if RX_HAS_LOCAL
	w->ctl->mode = M0_MODE_UD;
	if (visit(w->ctl))
		return -EIO;
	r->logical_cpu = UINT_MAX;
#endif
	r->expected_cpus = fki_num_cpus();
	r->portrait = portrait;
	r->draw_console = RX_HAS_CONSOLE && (visited_cpus + 1 == r->expected_cpus);
	r->session = get_random_u64() | 1ULL;
	r->expected_tsc = (u64)tsc_khz * 1000;
	r->frequency = fki_counter_frequency();
	r->expected_abi = fki_version();
	r->expected_image = w->image.bytes;
	r->ram_cookie = w->ram_cookie;
	if (rx_flatten(r))
		return -EOVERFLOW;
	w->ctl->mode = 1;
	if (visit(w->ctl) || r->observed_tsc != (u64)tsc_khz * 1000 ||
	    r->observed_cpus != fki_num_cpus() || r->observed_abi != fki_version() ||
	    r->observed_image != w->image.bytes || r->apic != cpu_data(cpu).topo.apicid ||
	    r->family != cpu_data(cpu).x86 || r->amd != (cpu_data(cpu).x86_vendor == X86_VENDOR_AMD)) {
		pr_err("ryxunx: platform entry failed, status=%llu vector=%llu\n",
		       w->ctl->status, w->ctl->fault_vec);
#if RX_LINKED
		pr_err("ryxunx: development PE guest rip=%llx va=%llx err=%llx\n",
		       w->ctl->fault_rip, w->ctl->fault_cr2, w->ctl->fault_err);
#endif
		return -EIO;
	}
#if RX_LINKED
	if (!visited_cpus && lock_tree_page(w, r))
		return -EIO;
	if (r->darwin != 25 || r->parsed_cpus != r->expected_cpus ||
	    r->video_width != 2560 || r->video_height != 1600 || r->portrait != portrait)
		return -EPROTO;
	linked_major = r->darwin;
#if RX_HAS_LOCAL
	if (r->logical_cpu != cpu)
		return -EPROTO;
	gs_checks++;
#endif
#if RX_HAS_MACHINE
	if (check_machine(r, true)) {
		pr_err("ryxunx: CPU validation failed cpu=%u subtype=%u line=%u slots=%u mask=%u ns=%llu tsc=%llu\n",
		       cpu, r->cpu_subtype, r->cache_line, r->thread_slots, r->xsave_mask,
		       r->darwin_ns, r->darwin_tsc);
		return -EPROTO;
	}
#endif
#endif
	/* The guest yields before each host operation. FKI can sleep here
	 * because visit() has restored Linux's stack, tables and interrupts. */
	if (r->request != RX_REQUEST_POWER)
		return -EPROTO;
	r->ticks = fki_counter();
	r->frequency = fki_counter_frequency();
	if (fki_power_read(&r->power))
		return -EIO;
	if (visit(w->ctl) || r->request != RX_REQUEST_GPT)
		return -EPROTO;
	if (serve_disk(w, r) || r->request != RX_REQUEST_FINISHED ||
	    (r->draw_console && r->console_frames != 1))
		return -EIO;
	last_usable = r->last_usable;
	if (record_pack(r))
		return -EPROTO;
	platform_cpus = r->observed_cpus;
	amd_family = r->amd ? r->family : 0;
	visited_cpus++;
	if (visited_cpus == 1)
		pr_info("ryxunx: XNU SecureDT ABI=%llu logical_cpus=%llu tsc=%llu bytes=%llu AMD=%u capacity=%u/%u\n",
			r->observed_abi, r->observed_cpus, r->observed_tsc, r->observed_image,
			amd_family, r->addressable_cores, r->addressable_threads);
	w->ctl->mode = 0;
	return 0;
}

static long verify_pages(void *arg)
{
	struct rx_world *w = arg;
	struct rx_mailbox *box = w->channel.va;
	unsigned long off;
	unsigned int cycle;

	descriptor_tables(w->ctl);
	for (cycle = 0; cycle < 2; ++cycle) {
		for (off = 0; off < w->image.bytes; off += PAGE_SIZE) {
			const u64 *page = image_page(w, off);
			u64 expected = switches + 1;
			unsigned int i;
			int rc;

			box->sequence = expected;
			box->address = w->image.low + off;
			box->observed_cr3 = box->ack = 0;
			for (i = 0; i < PAGE_SIZE / sizeof(u64); ++i)
				expected = ror64(expected, 3) + page[i];
			rc = visit(w->ctl);
			if (rc || box->ack != switches + 1 || box->result != expected ||
			    box->observed_cr3 != w->ctl->for_cr3 ||
			    box->observed_cr3 == w->ctl->lin_cr3) {
				pr_err("ryxunx: FKI space page %lu failed, exception %llu\n",
				       off >> PAGE_SHIFT, w->ctl->fault_vec);
				return -EIO;
			}
			switches++;
			cond_resched();
		}
	}
	pages = w->image.bytes >> PAGE_SHIFT;
	return 0;
}

static DEFINE_MUTEX(video_lock);
/* ACPI drivers do not all emit change events on the same schedule. Poll
 * the Linux system pack from a freezable worker. Only changed snapshots
 * require a guest visit. PM transitions and VT snapshots share this lock. */
static long refresh_battery(void *arg)
{
	struct rx_world *w = arg;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	struct fki_power sample;

	if (r->request != RX_REQUEST_FINISHED)
		return 0;
	if (fki_power_read(&sample))
		return -EIO;
	if (!memcmp(&sample, &r->power, sizeof(sample)))
		return 0;
	r->power = sample;
	r->ticks = fki_counter();
	r->frequency = fki_counter_frequency();
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	w->ctl->mode = 1;
	r->request = RX_REQUEST_BATTERY;
	if (visit(w->ctl) || r->request != RX_REQUEST_FINISHED || record_pack(r))
		return -EPROTO;
	WRITE_ONCE(pack_updates, pack_updates + 1);
	return 0;
}

static void battery_poll(struct work_struct *work);
static DECLARE_DELAYED_WORK(pack_work, battery_poll);

static void battery_poll(struct work_struct *work)
{
	int rc = 0;

	if (mutex_trylock(&video_lock)) {
		cpus_read_lock();
		rc = work_on_cpu(cpumask_first(cpu_online_mask), refresh_battery, &active);
		cpus_read_unlock();
		mutex_unlock(&video_lock);
	}
	if (rc) {
		WRITE_ONCE(pack_failures, pack_failures + 1);
		pr_err_ratelimited("ryxunx: battery refresh failed (%d)\n", rc);
	}
	queue_delayed_work(system_freezable_wq, &pack_work, 3 * HZ);
}
#if RX_HAS_IO
#include "rx_devices.h"
#include "rx_frame_host.h"
#if RX_HAS_CHANNEL
#include "rx_channel_host.h"
#endif
#if RX_HAS_HOSTCALL
#include "rx_venus_host.h"
#endif
#endif
#if RX_HAS_CONSOLE
/* The upstream viewer consumes an immutable XRGB image followed by
 * a 16-byte frame descriptor. No mmap, writes or host pointers. */
struct rx_snapshot {
	u8 pixels[RX_VIDEO_BYTES];
	u64 seq;
	u32 width, height;
};
static atomic_t snapshot_open = ATOMIC_INIT(0);

static int console_open(struct inode *inode, struct file *file)
{
	struct rx_boot_record *r = active.channel.va + RX_BOOT_SLOT;
	struct rx_snapshot *s;

	BUILD_BUG_ON(sizeof(*s) != RX_VIDEO_BYTES + 16);
	if (atomic_cmpxchg(&snapshot_open, 0, 1))
		return -EBUSY;
	s = vmalloc(sizeof(*s));
	if (!s) {
		atomic_set(&snapshot_open, 0);
		return -ENOMEM;
	}
	mutex_lock(&video_lock);
	if (r->request != RX_REQUEST_FINISHED || r->console_frames != r->wake_count + 1) {
		mutex_unlock(&video_lock);
		vfree(s);
		atomic_set(&snapshot_open, 0);
		return -EAGAIN;
	}
	memcpy(s->pixels, active.video, sizeof(s->pixels));
	s->seq = (u64)r->console_frames * 2;
	s->width = r->video_width;
	s->height = r->video_height;
	mutex_unlock(&video_lock);
	file->private_data = s;
	return nonseekable_open(inode, file);
}

static ssize_t console_read(struct file *file, char __user *out, size_t len, loff_t *pos)
{
	return simple_read_from_buffer(out, len, pos, file->private_data,
				       sizeof(struct rx_snapshot));
}

static int console_release(struct inode *inode, struct file *file)
{
	vfree(file->private_data);
	atomic_set(&snapshot_open, 0);
	return 0;
}
static const struct file_operations console_ops = {
	.owner = THIS_MODULE, .open = console_open, .read = console_read, .release = console_release,
};
static struct miscdevice console_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "ryxunx-console",
	.fops = &console_ops,
	.mode = 0400,
};
#endif

static unsigned int sleep_cycles, pm_failures;
module_param(sleep_cycles, uint, 0444);
module_param(pm_failures, uint, 0444);

/* Synchronous PE visits only. There are no background vCPUs or outstanding
 * I/O at the point of registration. The PM core serializes notifications
 * with unregistration, which must precede freeing any world storage. */
static long advance_power(void *arg)
{
	bool resume = *(bool *)arg;
	struct rx_world *w = &active;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;

	if (r->request != (resume ? RX_REQUEST_PARKED : RX_REQUEST_FINISHED) ||
	    r->wake_count != sleep_cycles)
		return -EPROTO;
	if (fki_power_read(&r->power))
		return -EIO;
	r->ticks = fki_counter();
	r->frequency = fki_counter_frequency();
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	w->ctl->mode = 1;
	r->request = resume ? RX_REQUEST_WAKE : RX_REQUEST_PARK;
#if RX_HAS_LOCAL
	r->logical_cpu = UINT_MAX;
#endif
	if (visit(w->ctl))
		return -EIO;
#if RX_HAS_LOCAL
	if (r->logical_cpu != smp_processor_id())
		return -EPROTO;
	gs_checks++;
#endif
#if RX_HAS_MACHINE
	if (check_machine(r, false))
		return -EPROTO;
#endif
	if (!resume)
		return r->request == RX_REQUEST_PARKED ? 0 : -EPROTO;
	if (r->request != RX_REQUEST_CHECK_DISK || serve_disk(w, r) ||
	    r->request != RX_REQUEST_FINISHED ||
	    r->wake_count != sleep_cycles + 1 || last_usable != r->last_usable ||
	    (RX_HAS_CONSOLE && r->console_frames != r->wake_count + 1))
		return -EIO;
	return record_pack(r);
}

static int pm_visit(bool resume)
{
	int rc;

	mutex_lock(&video_lock);
	cpus_read_lock();
	/* Descriptor state may have been reconstructed by Linux on wake. */
	rc = work_on_cpu(cpumask_first(cpu_online_mask), advance_power, &resume);
	cpus_read_unlock();
	mutex_unlock(&video_lock);
	if (rc) {
		pm_failures++;
		pr_err("ryxunx: %s platform transaction failed (%d)\n",
		       resume ? "resume" : "suspend", rc);
	}
	return rc;
}

static int prepare_sleep(void)
{
	return pm_visit(false);
}

static void leave_sleep(void)
{
	if (!pm_visit(true))
		sleep_cycles++;
}

static const struct fki_sleep_ops power_ops = {
	.prepare = prepare_sleep,
	.resume = leave_sleep,
};

static void release_world(struct rx_world *w)
{
	struct page *p, *next;

	list_for_each_entry_safe(p, next, &w->tables, lru) {
		list_del(&p->lru);
		__free_page(p);
	}
	if (w->region)
		__free_pages(w->region, M0_REGION_ORDER);
	if (w->channel.handle)
		fki_contig_free(&w->channel);
	vfree(w->platform);
	vfree(w->private_data);
	vfree(w->dt_page);
	vfree(w->video);
	vfree(w->ram);
	vfree(w->rpc);
#if RX_HAS_THREADS
	vfree(w->stack_settings);
	vfree(w->worker_stack);
#endif
	if (w->image.lease)
		fki_image_put(&w->image);
	else
		vfree(w->image.base);
}

/* Registration order is the reverse of teardown, including a failed init. */
static struct miscdevice *const pe_devices[] = {
#if RX_HAS_CONSOLE
	&console_dev,
#endif
#if RX_HAS_IO
	&device_sample_dev,
#endif
#if RX_HAS_CHANNEL
	&att_dev,
#endif
#if RX_HAS_HOSTCALL
	&venus_dev,
	&submit_dev,
#endif
	NULL
};
static unsigned int registered_devices;

static void unbind_services(void)
{
	while (registered_devices)
		misc_deregister(pe_devices[--registered_devices]);
	fki_power_unbind(&power_ops);
}

static int __init rx_machine_init(void)
{
	struct rx_world *w = &active;
	int rc;

	BUILD_BUG_ON(sizeof(struct rx_mailbox) != 40 || PAGE_SHIFT != 12 ||
		     offsetof(struct m0_ctl, for_cr3) != 0x10 ||
		     offsetof(struct m0_ctl, for_idtr) != 0x90 ||
		     offsetof(struct m0_ctl, nmi_unexpected) != 0xe0);
#if RX_HAS_LOCAL
	BUILD_BUG_ON(offsetof(struct m0_ctl, lin_gs) != 0xe8 ||
		     offsetof(struct m0_ctl, for_gs) != 0xf0 ||
		     offsetof(struct m0_ctl, expected_ud) != 0xf8 ||
		     offsetof(struct m0_ctl, spin_cycles) != 0xc0 ||
		     offsetof(struct m0_ctl, probe_ready) != 0x100 ||
		     offsetof(struct m0_ctl, probe_ack) != 0x108 || M0_MODE_SPIN != 4 ||
		     sizeof(struct m0_ctl) > M0_OFF_MBOX || M0_MODE_UD != 3);
#endif
	if (!boot_cpu_has(X86_FEATURE_HYPERVISOR) ||
	    !dmi_match(DMI_PRODUCT_NAME, "ryxunx-fki-test") ||
	    !boot_cpu_has(X86_FEATURE_NX) || fki_version() != FKI_VERSION)
		return -ENODEV;
	INIT_LIST_HEAD(&w->tables);
	rc = fki_image_get(&w->image);
	if (rc == -ENODATA) {
		void *fixture = vzalloc(16 * PAGE_SIZE);

		if (!fixture)
			return -ENOMEM;
		get_random_bytes(fixture, 16 * PAGE_SIZE);
		w->image = (struct fki_image_view){.base = fixture,
			.low = RX_FIXTURE, .bytes = 16 * PAGE_SIZE};
	} else if (rc) {
		return rc;
	}
	rc = load_platform(w);
	if (!rc)
		rc = prepare_image(w);
	if (!rc)
		rc = fki_contig_alloc((1 + RX_IO_PAGES) * PAGE_SIZE, &w->channel);
	if (!rc)
		rc = build_space(w);
	if (!rc) {
		unsigned int cpu;

		cpus_read_lock();
		for_each_online_cpu(cpu) {
			rc = work_on_cpu(cpu, verify_platform, w);
			if (rc)
				break;
		}
		if (!rc)
			rc = work_on_cpu(cpumask_first(cpu_online_mask), verify_pages, w);
#if RX_HAS_LOCAL
		if (!rc)
			rc = work_on_cpu(cpumask_first(cpu_online_mask), rx_nmi_check, w);
#endif
		cpus_read_unlock();
	}
	if (!rc)
		rc = fki_power_bind(&power_ops);
	while (!rc && pe_devices[registered_devices]) {
		rc = misc_register(pe_devices[registered_devices]);
		if (rc) {
			unbind_services();
			break;
		}
		++registered_devices;
	}
	if (rc) {
		release_world(w);
		return rc;
	}
	queue_delayed_work(system_freezable_wq, &pack_work, 3 * HZ);
	pr_info("ryxunx: FKI separate page tables, %s pages=%lu, visits=%lu, %s\n",
		w->image.lease ? "Mach-O" : "test", pages, switches,
		RX_LINKED ? "measured PE W^X" : "RO/NX");
	return 0;
}

static void __exit rx_machine_exit(void)
{
	cancel_delayed_work_sync(&pack_work);
	unbind_services();
	release_world(&active);
}
module_init(rx_machine_init);
module_exit(rx_machine_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ryxunx VM-only FKI world-switch and image integrity test");
