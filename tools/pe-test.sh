#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
export OUT=${OUT:-$PWD/build}
RX_LINKED=0 bash tools/pe.sh
pe=$OUT/pe
temp=$(mktemp -d "$pe/tests.XXXXXX")
trap 'rm -rf -- "$temp"' EXIT
python3 vm/testdisk.py "$temp/disk.raw"
if python3 vm/testdisk.py "$temp/disk.raw" 2>/dev/null; then
    echo "Overwrote existing test disk" >&2
    exit 1
fi
cc -std=gnu11 -Wall -Wextra -Werror linux/tree_fixture.c -o "$temp/tree"
cc -std=gnu11 -Wall -Wextra -Werror -Ilinux -Wl,--gc-sections -pie \
    xnu/pe/test.c "$pe/start.o" "$pe/device_tree.o" "$pe/io.o" "$pe/cooperate.o" -o "$temp/read"
"$temp/tree" | "$temp/read" "$temp/disk.raw"
cc -std=gnu11 -Wall -Wextra -Werror -Ilinux -I xnu/pe \
    xnu/pe/io_test.c "$pe/io.o" "$pe/cooperate.o" -o "$temp/io"
"$temp/io" "$temp/disk.raw"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -mno-red-zone -Ilinux -Itests/pe \
    -Iupstream/xnu-patches/include -Iupstream/gpu/xnu-drm tests/pe/services.c "$pe/cooperate.o" -o "$temp/services"
"$temp/services" "$temp/disk.raw"
