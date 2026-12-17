#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}"
bash tools/fetch.sh
mkdir -p "$OUT/display"
cp upstream/tools/hosted/xnu-vt/{xnu-vt.c,xnu-vt-vk.c,xnu-vt-vk.h} host/{panel.h,timing.h,mirror.h,mirror.c} "$OUT/display"
patch -d "$OUT/display" --batch --fuzz=0 -p1 < host/xnu-vt.patch
patch -d "$OUT/display" --batch --fuzz=0 -p1 < host/mirror.patch
cc -Wall -Wextra -O2 -Werror -o "$OUT/ryxunx-vt" "$OUT/display/"*.c $(pkg-config --cflags --libs libdrm vulkan) -lpthread
cc -Wall -Wextra -O2 -Werror -o "$OUT/panel-test" host/panel_test.c $(pkg-config --cflags --libs libdrm)
"$OUT/panel-test"
