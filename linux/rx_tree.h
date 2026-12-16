/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RYXUNX_RX_TREE_H
#define RYXUNX_RX_TREE_H
#include "fki_boot.h"

/* Build a packed Apple device tree from facts supplied by Linux. The
 * serialized form contains no host addresses and uses 4-byte alignment. */
struct rx_flat {
	unsigned char *p;
	unsigned int left;
};

static int rx_append(struct rx_flat *dt, const void *src, unsigned int n)
{
	unsigned int bytes = (n + 3U) & ~3U;
	if (bytes < n || bytes > dt->left)
		return -1;
	memcpy(dt->p, src, n);
	memset(dt->p + n, 0, bytes - n);
	dt->left -= bytes;
	dt->p += bytes;
	return 0;
}

static int rx_prop(struct rx_flat *dt, const char *key, const void *value, unsigned int n)
{
	char field[32] = {};
	unsigned int len = strlen(key);
	if (len >= sizeof(field))
		return -1;
	memcpy(field, key, len);
	return rx_append(dt, field, sizeof(field)) || rx_append(dt, &n, sizeof(n)) ||
	       rx_append(dt, value, n);
}

static int rx_node(struct rx_flat *dt, const char *name, unsigned int properties, unsigned int children)
{
	unsigned int counts[] = {properties + 1, children};
	return rx_append(dt, counts, sizeof(counts)) || rx_prop(dt, "name", name, strlen(name) + 1);
}

static int rx_flatten(struct rx_boot_record *r)
{
	struct rx_flat dt = {r->tree, sizeof(r->tree)};

	r->version = RX_BOOT_VERSION;
	r->length = 0;
	if (rx_node(&dt, "device-tree", 0, 2) ||
	    rx_node(&dt, "chosen", 0, 1) ||
	    rx_node(&dt, "ryxunx", 3, 0) ||
	    rx_prop(&dt, "fki-version", &r->expected_abi, 8) ||
	    rx_prop(&dt, "logical-cpus", &r->expected_cpus, 8) ||
	    rx_prop(&dt, "image-bytes", &r->expected_image, 8) ||
	    rx_node(&dt, "efi", 0, 1) ||
	    rx_node(&dt, "platform", 1, 0) ||
	    rx_prop(&dt, "TSCFrequency", &r->expected_tsc, 8))
		return -1;
	r->length = sizeof(r->tree) - dt.left;
	return 0;
}
#endif
