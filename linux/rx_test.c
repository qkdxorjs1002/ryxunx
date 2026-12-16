// SPDX-License-Identifier: GPL-2.0-only
/* VM integration test. This is a consumer of FKI, not the XNU loader. */
#include <linux/module.h>
#include <linux/preempt.h>
#include <linux/irqflags.h>
#include "fki.h"

/* Exercise both directions through the real Linux ARP stack on xnu0.
 * Sender address matches the locally administered address of XnuEthernet. */
static int check_l2(void)
{
	static const u8 request[42] = {
		0xff,0xff,0xff,0xff,0xff,0xff, 2,0x58,0x4e,0x55,0,1, 8,6,
		0,1, 8,0, 6,4, 0,1,
		2,0x58,0x4e,0x55,0,1, 192,168,77,2,
		0,0,0,0,0,0, 192,168,77,1
	};
	static u8 frame[1518];
	fki_u64 stop;

	if (fki_net_send(request, sizeof(request)) != sizeof(request))
		return -EIO;
	stop = fki_counter() + fki_counter_frequency() * 2;
	while (fki_counter() < stop) {
		long n = fki_net_recv(frame, sizeof(frame));

		if (n < 0)
			return n;
		if (n >= sizeof(request) && !memcmp(frame, request + 6, 6) &&
		    !memcmp(frame + 12, request + 12, 9) && frame[21] == 2 &&
		    !memcmp(frame + 28, request + 38, 4) &&
		    !memcmp(frame + 32, request + 22, 10))
			return 0;
		fki_idle_until(stop, 1000000, NULL);
	}
	return -ETIMEDOUT;
}

#define CHECK(cond) do { if (!(cond)) { \
	pr_err("ryxunx: test failed at %d: %s\n", __LINE__, #cond); \
	goto out; } } while (0)

static int __init rx_init(void)
{
	struct fki_region reg = {}, other = {};
	unsigned long flags = 0, before;
	bool chan = false, entered = false;
	fki_u64 then, sec, nsec, size;
	void *file = NULL;
	char buf[16] = {};
	int i, err = -EINVAL;

	CHECK(fki_version() == FKI_VERSION);
	CHECK(fki_bind_cpu(0) == 0);
	CHECK(fki_contig_alloc(0, &other) == -EINVAL);
	CHECK(fki_contig_alloc(~0UL, &other) == -E2BIG);
	CHECK(fki_contig_alloc(4097, &reg) == 0);
	CHECK(reg.size == 8192 && !*(u64 *)reg.va);
	CHECK(fki_contig_alloc(4096, &other) == -EBUSY);
	CHECK(fki_chan_open(1) == 0);
	chan = true;
	CHECK(fki_chan_open(1) == -EBUSY);
	file = fki_file_open("/fixture", 0, &size);
	CHECK(file && size == 8);
	before = preempt_count();
	then = fki_counter();
	CHECK(fki_counter_frequency() == 1000000000);
	for (i = 0; i < 128; i++) {
		flags = fki_enter(NULL, NULL);
		entered = true;
		CHECK(irqs_disabled() && fki_cpu_id() == 0);
		fki_yield();
		CHECK(irqs_disabled());
		fki_leave(flags, NULL);
		entered = false;
		CHECK(!irqs_disabled() && preempt_count() == before);
	}
	CHECK(fki_counter() > then);
	flags = fki_enter(NULL, NULL);
	entered = true;
	fki_idle_until(fki_counter() + 1000000, 2000000, NULL);
	fki_realtime(&sec, &nsec);
	CHECK(sec && nsec < 1000000000);
	CHECK(fki_file_rw(file, 0, buf, sizeof(buf), 3) == 5);
	CHECK(!memcmp(buf, "34567", 5));
	CHECK(fki_file_rw(file, 1, buf, 1, 0) == -EBADF);
	CHECK(fki_chan_write(1, "from-fki", 8) == 8);
	CHECK(fki_hostcall(&reg.pa, sizeof(reg.pa), buf, sizeof(buf)) == 3);
	CHECK(!memcmp(buf, "ack", 3));
	CHECK(!memcmp(reg.va, "shared", 6));
	CHECK(fki_chan_read(1, buf, sizeof(buf)) == 8);
	CHECK(!memcmp(buf, "from-svc", 8));
	CHECK(fki_events() & FKI_EVENT_CHAN(1));
	CHECK(check_l2() == 0);
	fki_leave(flags, NULL);
	entered = false;
	CHECK(!irqs_disabled() && preempt_count() == before);
	err = 0;
out:
	if (entered)
		fki_leave(flags, NULL);
	if (chan)
		fki_chan_close(1);
	fki_file_close(file);
	if (reg.va)
		fki_contig_free(&reg);
	if (other.va)
		fki_contig_free(&other);
	return err;
}

static void __exit rx_exit(void) {}
module_init(rx_init);
module_exit(rx_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ryxunx FKI guest integration tests");
