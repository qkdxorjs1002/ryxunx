// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include "fki_power.h"

static unsigned int cycles;
static bool parked;
module_param(cycles, uint, 0444);

static int prepare(void)
{
	parked = true;
	return 0;
}
static void resume(void)
{
	if (parked)
		++cycles;
	parked = false;
}
static const struct fki_sleep_ops client = { prepare, resume };

static int __init begin(void)
{
	struct fki_power s;

	if (fki_power_read(&s) || s.online || s.present != 1 ||
	    s.percent != 75 || s.charging || s.voltage_uv != 11400000) {
		pr_err("ryxunx: unexpected VM pack ac=%d present=%d cap=%d charging=%d uV=%d\n",
		       s.online, s.present, s.percent, s.charging, s.voltage_uv);
		return -EINVAL;
	}
	return fki_power_bind(&client);
}
static void __exit end(void) { fki_power_unbind(&client); }
module_init(begin);
module_exit(end);
MODULE_LICENSE("GPL");
