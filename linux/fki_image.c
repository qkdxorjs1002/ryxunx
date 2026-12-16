// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/mm.h>
#include <linux/vmalloc.h>
#include "fki.h"
#include "fki_image.h"

static DEFINE_MUTEX(image_lock);
static struct fki_region image;
static unsigned long guest_low;

int fki_image_reserve(unsigned long bytes, struct fki_region *r)
{
	void *ptr;

	if (!r || !bytes || bytes > (512UL << 20))
		return -EINVAL;
	ptr = vzalloc(bytes);
	if (!ptr)
		return -ENOMEM;
	mutex_lock(&image_lock);
	if (image.handle) {
		mutex_unlock(&image_lock);
		vfree(ptr);
		return -EBUSY;
	}
	image = (struct fki_region){ .va = ptr, .size = bytes, .handle = ptr };
	*r = image;
	mutex_unlock(&image_lock);
	return 0;
}
EXPORT_SYMBOL(fki_image_reserve);

int fki_image_publish(const struct fki_region *r, unsigned long low)
{
	int ret = 0;

	mutex_lock(&image_lock);
	if (!r || !image.handle || r->handle != image.handle || r->va != image.va ||
	    r->size != image.size || !PAGE_ALIGNED(low) ||
	    low < 0xffffff8000000000UL || low > 0xffffff8040000000UL - PAGE_ALIGN(image.size))
		ret = -EINVAL;
	else if (guest_low)
		ret = -EALREADY;
	else
		guest_low = low;
	mutex_unlock(&image_lock);
	return ret;
}
EXPORT_SYMBOL(fki_image_publish);

int fki_image_lock(struct fki_image_view *view)
{
	if (!view)
		return -EINVAL;
	mutex_lock(&image_lock);
	if (!guest_low) {
		mutex_unlock(&image_lock);
		return -ENODATA;
	}
	*view = (struct fki_image_view){
		.base = image.va, .low = guest_low, .bytes = image.size,
	};
	return 0;
}
EXPORT_SYMBOL_GPL(fki_image_lock);

void fki_image_unlock(void)
{
	mutex_unlock(&image_lock);
}
EXPORT_SYMBOL_GPL(fki_image_unlock);

void fki_image_release(struct fki_region *r)
{
	void *ptr;

	mutex_lock(&image_lock);
	if (!r || !image.handle || r->handle != image.handle) {
		mutex_unlock(&image_lock);
		return;
	}
	ptr = image.handle;
	guest_low = 0;
	image = (struct fki_region){};
	*r = (struct fki_region){};
	mutex_unlock(&image_lock);
	vfree(ptr);
}
EXPORT_SYMBOL(fki_image_release);
