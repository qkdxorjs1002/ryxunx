/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_FKI_IMAGE_H
#define RYXUNX_FKI_IMAGE_H
/* The host's staging view is RW/NX. No promise of physical contiguity. */
struct fki_region;
int fki_image_reserve(unsigned long bytes, struct fki_region *r);
/* Publish after the entire image has been validated and copied. The image
 * owner must not change its pages again. Release waits for readers. */
int fki_image_publish(const struct fki_region *r, unsigned long low);
void fki_image_release(struct fki_region *r);
#ifdef __KERNEL__
struct fki_image_view {
    const void *base;
    unsigned long low, bytes;
};
/* Linux-side view, valid only until fki_image_unlock on the same task. */
int fki_image_lock(struct fki_image_view *view);
void fki_image_unlock(void);
#endif
#endif
