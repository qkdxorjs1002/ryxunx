#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Link the actual Intel developer source's startup allocator into a
# freestanding test. The VM later calls the Mach-O versions directly.
set -euo pipefail
cd "$(dirname "$0")/.."
export OUT=${OUT:-$PWD/build}
export XNU_SRC=${XNU_SRC:-$OUT/xnu}
mkdir -p "$OUT"
build=$(mktemp -d "$OUT/ram-test.XXXXXX")
python3 - "$XNU_SRC" "$build" <<'PY'
from pathlib import Path
import sys
src, out = map(Path, sys.argv[1:])
def between(file, start, end):
    text = (src/file).read_text()
    pos = text.index(start)
    return text[pos:text.index(end,pos)]
allocator = "osfmk/i386/i386_vm_init.c"
parts = [
    between("pexpert/pexpert/i386/boot.h", "typedef struct EfiMemoryRange {", "} EfiMemoryRange;")+"} EfiMemoryRange;",
    between("osfmk/i386/pmap.h", "typedef struct pmap_memory_regions {", "} pmap_memory_region_t;")+"} pmap_memory_region_t;",
    "extern pmap_memory_region_t pmap_memory_regions[];",
    between(allocator, "#define LG_PPNUM_PAGES ", "boolean_t       memmap ="),
    between(allocator, "unsigned int\npmap_free_pages(void)", "/*\n * Record which high pages"),
    between(allocator, "boolean_t\npmap_next_page(\n", "/*\n * Returns true if the address lies")
]
(out/"pmap-allocator.h").write_text("\n".join(parts))
PY
"${CC:-cc}" -std=gnu11 -Wall -Werror -Wextra -O2 -Ilinux -I"$build" xnu/memory_test.c -o "$build/ram"
"$build/ram"
