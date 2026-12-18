#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# No VM, display device, SDK or network needed. Always test the pinned code.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
headers=upstream/gpu/xnu-cpu-metal/src/xnu-m2v-bridge/include
w=$(mktemp -d "${OUT:-/tmp}/m2v-check.XXXXXXXX")
trap 'rm -rf -- "$w"' EXIT
cp -R upstream/gpu/xnu-m2v-remote/. "$w/"
grep -qx '#define XR_VERSION 7' "$w/proto.h"
patch -f -s -p1 -F0 -d "$w" <host/m2v-stream.patch
patch -f -s -p1 -F0 -d "$w" <host/m2v-wait.patch
patch -f -s -p1 -F0 -d "$w" <host/m2v-timeout.patch
python3 "$w/gen.py" "$headers/xnu_m2v.h" >/dev/null
flags=(-std=gnu11 -O2 -pthread -Wall -Wno-discarded-qualifiers -Wno-unused-function -I"$headers" -I"$w")
cc "${flags[@]}" host/m2v-wait-test.c -o "$w/wait"
cc "${flags[@]}" -ffunction-sections -fdata-sections -Wl,--gc-sections \
    host/m2v-timeout-test.c -o "$w/timeout"
if ! "$w/wait" 2>"$w/peer-loss.log"; then
    cat "$w/peer-loss.log" >&2
    exit 1
fi
"$w/timeout"
