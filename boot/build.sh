#!/usr/bin/env bash
# SPDX-License-Identifier: APSL-2.0
set -euo pipefail
cd "$(dirname "$0")/.."
export OUT=${OUT:-$PWD/build}
export XNU_SRC=${XNU_SRC:-$OUT/xnu}
bash tools/fetch.sh --xnu
bash tools/image.sh
mkdir -p "$OUT/boot"
flags=(-m32 -malign-double -march=i686 -ffreestanding -fno-stack-protector -fno-pie -fno-pic
       -fno-builtin -O2 -Wall -Wextra -Werror -I"$OUT/xnu-ko" -I"$XNU_SRC/pexpert")
cc "${flags[@]}" -c boot/loader.c -o "$OUT/boot/loader.o"
cc "${flags[@]}" -c boot/entry.S -o "$OUT/boot/entry.o"
cc "${flags[@]}" -c "$OUT/xnu-ko/macho.c" -o "$OUT/boot/macho.o"
ld -m elf_i386 -T boot/layout.ld -o "$OUT/boot/ryxunx.elf" "$OUT/boot/"{entry,loader,macho}.o
ROOT=${ROOT:-/} bash boot/efi-build.sh
