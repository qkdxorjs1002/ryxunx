// SPDX-License-Identifier: APSL-2.0
/* Host staging only. Do not jump to a native Mach-O entry on the Linux
 * stack. The Intel booter enters protected mode with paging disabled. */
#include <linux/module.h>
#include "macho.h"
#include "fki_image.h"

static struct fki_region storage;

static int __init stage_init(void)
{
    const void *file;
    unsigned long len;
    void *ref;
    struct xnu_image img;
    int err;

    if (fki_version() != FKI_VERSION)
        return -EPROTO;
    err = fki_blob_get("ryxunx/kernel", &file, &len, &ref);
    if (err)
        return err;
    err = macho_load(&img, file, len, ~0UL);
    if (err)
        goto out;
    err = fki_image_reserve(img.vmhigh - img.vmlow, &storage);
    if (!err) {
        err = macho_copy(&img, storage.va);
        if (!err)
            err = fki_image_publish(&storage, img.vmlow);
        if (err)
            fki_image_release(&storage);
        else {
            static const char msg[] = "ryxunx: x86_64 Mach-O staged (RW, NX); no entry attempted";
            fki_log(msg, sizeof(msg) - 1);
        }
    }
out:
    fki_blob_put(ref);
    return err;
}

static void __exit stage_exit(void)
{
    fki_image_release(&storage);
}

module_init(stage_init);
module_exit(stage_exit);
MODULE_LICENSE("Apple Public Source License");
MODULE_DESCRIPTION("ryxunx x86_64 XNU image staging");
