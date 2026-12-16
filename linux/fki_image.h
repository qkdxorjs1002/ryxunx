/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef RYXUNX_FKI_IMAGE_H
#define RYXUNX_FKI_IMAGE_H
/* The host's staging view is RW/NX. No promise of physical contiguity. */
struct fki_region;
int fki_image_reserve(unsigned long bytes, struct fki_region *r);
void fki_image_release(struct fki_region *r);
#endif
