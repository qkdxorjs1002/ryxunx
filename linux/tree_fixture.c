// SPDX-License-Identifier: GPL-2.0-only
/* Producer side for tools/pe-test.sh. Exchange bytes, no shared code. */
#include <stdio.h>
#include <string.h>
#include "rx_tree.h"

int main(void)
{
    struct rx_boot_record r = {.expected_abi=5, .expected_cpus=24,
        .expected_tsc=2000000000ULL, .expected_image=1ULL<<26};
    if (rx_flatten(&r) || !r.length) return 1;
    return fwrite(&r, sizeof(r), 1, stdout)!=1;
}
