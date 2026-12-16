// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/vmalloc.h>
#include "fki.h"
#include "fki_image.h"

int fki_image_reserve(unsigned long bytes, struct fki_region *r)
{
	void *ptr;

	if (!r || !bytes || bytes > (512UL << 20))
		return -EINVAL;
	ptr = vzalloc(bytes);
	if (!ptr)
		return -ENOMEM;
	*r = (struct fki_region){ .va=ptr, .size=bytes, .handle=ptr };
	return 0;
}
EXPORT_SYMBOL(fki_image_reserve);

void fki_image_release(struct fki_region *r)
{
	vfree(r->handle);
	*r = (struct fki_region){};
}
EXPORT_SYMBOL(fki_image_release);
