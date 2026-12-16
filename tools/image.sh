#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
bash tools/fetch.sh
: "${OUT:=$PWD/build}"
mkdir -p "$OUT/xnu-ko" "$OUT/fki-ko"
stage=$OUT/xnu-ko
cp upstream/xnu-ko/{macho.c,macho.h,xrt.h} xnu/{stage.c,inspect.c} linux/fki_image.h "$stage/"
cp upstream/fki-ko/fki.h "$OUT/fki-ko/"
patch -d "$stage" -p1 -f < xnu/macho-x86.patch
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror "$stage/inspect.c" "$stage/macho.c" -o "$OUT/inspect-xnu"
"$OUT/inspect-xnu" --selftest
if [[ $# == 1 ]]; then "$OUT/inspect-xnu" "$1"; fi
