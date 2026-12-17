// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/mm.h>
#include <linux/kref.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include "fki.h"
#include "fki_image.h"

/* The owner publishes at most one image. Views acquired by another
 * execution context (e.g. one resumed by a PM notifier) have their own
 * lifetime. No task holds a mutex across a guest visit or suspend. */
struct rx_image {
	struct kref refs;
	void *base;
	unsigned long low, bytes;
};

static DEFINE_MUTEX(image_lock);
static struct rx_image *current_image;

static void free_image(struct kref *ref)
{
	struct rx_image *img = container_of(ref, struct rx_image, refs);

	vfree(img->base);
	kfree(img);
}

int fki_image_reserve(unsigned long bytes, struct fki_region *r)
{
	struct rx_image *img;

	if (!r || !bytes || !PAGE_ALIGNED(bytes) || bytes > (512UL << 20))
		return -EINVAL;
	img = kzalloc(sizeof(*img), GFP_KERNEL);
	if (!img)
		return -ENOMEM;
	kref_init(&img->refs);
	img->base = vzalloc(bytes);
	if (!img->base) {
		kfree(img);
		return -ENOMEM;
	}
	img->bytes = bytes;
	mutex_lock(&image_lock);
	if (current_image) {
		mutex_unlock(&image_lock);
		kref_put(&img->refs, free_image);
		return -EBUSY;
	}
	current_image = img;
	*r = (struct fki_region){ .va = img->base, .size = bytes, .handle = img };
	mutex_unlock(&image_lock);
	return 0;
}
EXPORT_SYMBOL(fki_image_reserve);

int fki_image_publish(const struct fki_region *r, unsigned long low)
{
	struct rx_image *img;
	int ret = 0;

	mutex_lock(&image_lock);
	img = current_image;
	if (!r || !img || r->handle != img || r->va != img->base ||
	    r->size != img->bytes || !PAGE_ALIGNED(low) ||
	    low < 0xffffff8000000000UL || low > 0xffffff8040000000UL - img->bytes)
		ret = -EINVAL;
	else if (img->low)
		ret = -EALREADY;
	else
		img->low = low;
	mutex_unlock(&image_lock);
	return ret;
}
EXPORT_SYMBOL(fki_image_publish);

int fki_image_get(struct fki_image_view *view)
{
	struct rx_image *img;

	if (!view)
		return -EINVAL;
	mutex_lock(&image_lock);
	img = current_image;
	if (!img || !img->low) {
		mutex_unlock(&image_lock);
		return -ENODATA;
	}
	kref_get(&img->refs);
	*view = (struct fki_image_view){
		.base = img->base, .low = img->low, .bytes = img->bytes, .lease = img,
	};
	mutex_unlock(&image_lock);
	return 0;
}
EXPORT_SYMBOL_GPL(fki_image_get);

void fki_image_put(struct fki_image_view *view)
{
	struct rx_image *img = view->lease;

	*view = (struct fki_image_view){};
	if (img)
		kref_put(&img->refs, free_image);
}
EXPORT_SYMBOL_GPL(fki_image_put);

void fki_image_release(struct fki_region *r)
{
	struct rx_image *img;

	mutex_lock(&image_lock);
	img = current_image;
	if (!r || !img || r->handle != img) {
		mutex_unlock(&image_lock);
		return;
	}
	current_image = NULL;
	*r = (struct fki_region){};
	mutex_unlock(&image_lock);
	kref_put(&img->refs, free_image);
}
EXPORT_SYMBOL(fki_image_release);
