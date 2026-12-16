#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}"
: "${KDIR:=/lib/modules/$(uname -r)/build}"
[[ -e $KDIR/Module.symvers ]] || { echo "Kernel headers missing in $KDIR" >&2; exit 1; }
[[ $(uname -m) == x86_64 ]] || { echo 'Build on x86_64 Linux' >&2; exit 1; }
bash tools/fetch.sh
mkdir -p "$OUT/modules"
mod=$(cd "$OUT/modules" && pwd)
# Build against an unmodified, revision-checked upstream snapshot.
for file in fki.h fki_internal.h fki_common.c fki_hostcall.c fki_chan.c; do
    cp "upstream/fki-ko/$file" "$mod/$file"
done
cp linux/Kbuild linux/*.c linux/*.h "$mod/"
OUT="$OUT" bash tools/pe.sh
OUT="$OUT" bash tools/world.sh
make -s -C "$KDIR" M="$mod" -j"${JOBS:-4}" modules
modinfo -F vermagic "$mod/fki.ko"
export OUT
bash tools/image.sh
cp xnu/Kbuild "$OUT/xnu-ko/"
stage=$(cd "$OUT/xnu-ko" && pwd)
make -s -C "$KDIR" M="$stage" KBUILD_EXTRA_SYMBOLS="$mod/Module.symvers" -j"${JOBS:-4}" modules
modinfo -F vermagic "$stage/rx_stage.ko"
