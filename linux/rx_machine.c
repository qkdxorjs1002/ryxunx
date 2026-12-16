// SPDX-License-Identifier: GPL-2.0-only
/*
 * Test the x86_64 FKI address-space boundary inside the ryxunx VM.
 * Switch layout and descriptor handling adapted from David-Birk,
 * xnulinux-x86/m0/stage1 (2026, GPL-2.0-only), pinned by tools/world.sh.
 *
 * This is a cooperative kernel transition, not a security boundary. Only
 * the built-in routine from rx_foreign.inc executes in the foreign space.
 * Neither arbitrary entry points nor Linux pointers are accepted from users.
 */
#include <linux/cpu.h>
#include <linux/dmi.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/random.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <crypto/sha2.h>
#include <asm/desc.h>
#include <asm/nospec-branch.h>
#include <asm/processor.h>
#include <asm/traps.h>
#include <asm/tsc.h>
#include <asm/tlbflush.h>
#include "fki.h"
#include "fki_image.h"
#include "m0.h"
#include "pe_hash.h"
#include "rx_tree.h"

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
	struct list_head tables;
	u64 *root;
	bool five;
};

static unsigned long pages;
module_param(pages, ulong, 0444);
static unsigned long switches;
module_param(switches, ulong, 0444);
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
	rc = map(w, RX_CHANNEL, w->channel.pa, RX_WRITE);
	if (rc)
		return rc;
	if (!w->image.bytes || !PAGE_ALIGNED(w->image.bytes))
		return -EINVAL;
	for (i = 0; i < w->image.bytes; i += PAGE_SIZE) {
		unsigned long pfn = vmalloc_to_pfn(w->image.base + i);

		rc = map(w, w->image.low + i, PFN_PHYS(pfn), RX_DATA);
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
	*(u64 *)(base + M0_OFF_MBOX) = RX_CHANNEL;
}

static int visit(struct m0_ctl *c)
{
	struct desc_ptr gdtr, idtr, after;
	unsigned long flags, saved_cr2;
	u64 status;
	int rc = 0, cpu, tr;

	flags = fki_enter(NULL, NULL);
	cpu = fki_cpu_id();
	store_tr(tr);
	if (tr != M0_TR) {
		rc = -EINVAL;
		goto out;
	}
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
	write_cr2(saved_cr2);
	native_store_gdt(&after);
	if (memcmp(&after, &gdtr, sizeof(after)))
		rc = -EIO;
	store_idt(&after);
	store_tr(tr);
	if (status || c->nmi_unexpected || tr != M0_TR || __read_cr3() != c->lin_cr3 ||
	    memcmp(&after, &idtr, sizeof(after)) || !irqs_disabled())
		rc = -EIO;
out:
	fki_leave(flags, NULL);
	return rc;
}

static int supply_disk(struct rx_boot_record *r)
{
	unsigned long cookie;
	fki_u64 bytes;
	long n;
	void *file;

	/* Test VM only, fixed read-only handle and bounded LBA 1 transfer.
	 * No path or Linux address comes from the foreign side. */
	file = fki_file_open("/dev/nvme0n1", 0, &bytes);
	if (!file)
		return -ENODEV;
	cookie = fki_enter(NULL, NULL);
	n = fki_file_rw(file, 0, r->sector, sizeof(r->sector), 512);
	fki_leave(cookie, NULL);
	fki_file_close(file);
	if (n != sizeof(r->sector))
		return -EIO;
	r->disk_size = bytes;
	return 0;
}

static long verify_platform(void *arg)
{
	struct rx_world *w = arg;
	struct rx_boot_record *r = w->channel.va + RX_BOOT_SLOT;
	unsigned int cpu = smp_processor_id();

	BUILD_BUG_ON(RX_BOOT_SLOT + sizeof(*r) > PAGE_SIZE);
	descriptor_tables(w->ctl);
	w->ctl->for_cr3 = virt_to_phys(w->root);
	memset(r, 0, sizeof(*r));
	r->expected_cpus = fki_num_cpus();
	r->expected_tsc = (u64)tsc_khz * 1000;
	r->expected_abi = fki_version();
	r->expected_image = w->image.bytes;
	if (rx_flatten(r))
		return -EOVERFLOW;
	w->ctl->mode = 1;
	if (visit(w->ctl) || r->observed_tsc != (u64)tsc_khz * 1000 ||
	    r->observed_cpus != fki_num_cpus() || r->observed_abi != fki_version() ||
	    r->observed_image != w->image.bytes || r->apic != cpu_data(cpu).topo.apicid ||
	    r->family != cpu_data(cpu).x86 || r->amd != (cpu_data(cpu).x86_vendor == X86_VENDOR_AMD)) {
		pr_err("ryxunx: platform entry failed, status=%llu vector=%llu\n",
		       w->ctl->status, w->ctl->fault_vec);
		return -EIO;
	}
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
	if (supply_disk(r) || visit(w->ctl) || r->request != RX_REQUEST_FINISHED)
		return -EIO;
	last_usable = r->last_usable;
	pack_percent = r->power.percent;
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
			const u64 *page = w->image.base + off;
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

static int __init rx_machine_init(void)
{
	struct rx_world w = {};
	struct page *p, *next;
	void *fixture = NULL;
	int rc;

	BUILD_BUG_ON(sizeof(struct rx_mailbox) != 40 || PAGE_SHIFT != 12 ||
		     offsetof(struct m0_ctl, for_cr3) != 0x10 ||
		     offsetof(struct m0_ctl, for_idtr) != 0x90 ||
		     offsetof(struct m0_ctl, nmi_unexpected) != 0xe0);
	if (!boot_cpu_has(X86_FEATURE_HYPERVISOR) ||
	    !dmi_match(DMI_PRODUCT_NAME, "ryxunx-fki-test") ||
	    !boot_cpu_has(X86_FEATURE_NX) || fki_version() != FKI_VERSION)
		return -ENODEV;
	INIT_LIST_HEAD(&w.tables);
	rc = fki_image_lock(&w.image);
	if (rc == -ENODATA) {
		fixture = vzalloc(16 * PAGE_SIZE);
		if (!fixture)
			return -ENOMEM;
		get_random_bytes(fixture, 16 * PAGE_SIZE);
		w.image = (struct fki_image_view){fixture, RX_FIXTURE, 16 * PAGE_SIZE};
	} else if (rc) {
		return rc;
	}
	rc = load_platform(&w);
	if (!rc)
		rc = fki_contig_alloc(PAGE_SIZE, &w.channel);
	if (!rc)
		rc = build_space(&w);
	if (!rc) {
		unsigned int cpu;

		cpus_read_lock();
		/* Serial for now. Each test must run on the named CPU, using
		 * that CPU's descriptor tables and APIC identity. */
		for_each_online_cpu(cpu) {
			rc = work_on_cpu(cpu, verify_platform, &w);
			if (rc)
				break;
		}
		if (!rc)
			rc = work_on_cpu(cpumask_first(cpu_online_mask), verify_pages, &w);
		cpus_read_unlock();
	}
	if (!rc)
		pr_info("ryxunx: FKI separate page tables, %s pages=%lu, visits=%lu, RO/NX\n",
			fixture ? "test" : "Mach-O", pages, switches);
	list_for_each_entry_safe(p, next, &w.tables, lru) {
		list_del(&p->lru);
		__free_page(p);
	}
	if (w.region)
		__free_pages(w.region, M0_REGION_ORDER);
	if (w.channel.handle)
		fki_contig_free(&w.channel);
	vfree(w.platform);
	if (fixture)
		vfree(fixture);
	else
		fki_image_unlock();
	return rc;
}
static void __exit rx_machine_exit(void) {}
module_init(rx_machine_init);
module_exit(rx_machine_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ryxunx VM-only FKI world-switch and image integrity test");
