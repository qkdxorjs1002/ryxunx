// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include "fki_power.h"

/* A second client must not take over the live PE suspend callbacks. */
static int prepare(void) { return -EBUSY; }
static void resume(void) {}
static const struct fki_sleep_ops client = { prepare, resume };

static int __init begin(void)
{
	struct fki_power s;
	int rc;

	if (fki_power_read(&s) || s.online || s.present != 1 ||
	    s.percent != 75 || s.charging || s.voltage_uv != 11400000) {
		pr_err("ryxunx: unexpected VM pack ac=%d present=%d cap=%d charging=%d uV=%d\n",
		       s.online, s.present, s.percent, s.charging, s.voltage_uv);
		return -EINVAL;
	}
	rc = fki_power_bind(&client);
	if (!rc)
		fki_power_unbind(&client);
	return rc == -EBUSY ? 0 : -EPROTO;
}
static void __exit end(void) { }
module_init(begin);
module_exit(end);
MODULE_LICENSE("GPL");
