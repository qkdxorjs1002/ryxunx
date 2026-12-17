/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_FKI_IMAGE_H
#define RYXUNX_FKI_IMAGE_H
/* The host's staging view is RW/NX. No promise of physical contiguity. */
struct fki_region;
int fki_image_reserve(unsigned long bytes, struct fki_region *r);
/* Publish after the entire image has been validated and copied. The image
 * owner must not change its pages again. Readers keep their own leases. */
int fki_image_publish(const struct fki_region *r, unsigned long low);
void fki_image_release(struct fki_region *r);
#ifdef __KERNEL__
struct fki_image_view {
    const void *base;
    unsigned long low, bytes;
    void *lease;
};
/* Paired in process context. A reader can outlive the publishing module. */
int fki_image_get(struct fki_image_view *view);
void fki_image_put(struct fki_image_view *view);
#endif
#endif
