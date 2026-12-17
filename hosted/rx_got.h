/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the compiled kernel's __got slots missing from the classic local
 * relocation stream. No updates to executable pages or to kext bundles. */
#include <crypto/sha2.h>
struct rx_got_entry {
	u32 offset;
	u64 expected;
};
#include "rx_got_generated.h"

static bool rx_match(const void *image, size_t len)
{
	u8 digest[SHA256_DIGEST_SIZE];

	sha256(image, len, digest);
	return !memcmp(digest, rx_image_hash, sizeof(digest));
}

static int rx_slide_got(u8 *memory, u64 end, u64 slide)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(rx_got); ++i) {
		const struct rx_got_entry *e = &rx_got[i];

		if ((u64)e->offset + sizeof(u64) > end || e->offset % 8 ||
		    (i && e->offset <= rx_got[i - 1].offset) ||
		    e->expected > U64_MAX - slide ||
		    *(u64 *)(memory + e->offset) != e->expected)
			return -ENOEXEC;
	}
	for (i = 0; i < ARRAY_SIZE(rx_got); ++i)
		*(u64 *)(memory + rx_got[i].offset) += slide;
	pr_info("ryxunx: verified image, local GOT relocations=%zu\n", ARRAY_SIZE(rx_got));
	return 0;
}
