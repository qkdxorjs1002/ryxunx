#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run against the same patched classes as the product, natively on the
# build Mac. No GPU, accelerator service, signing identity or root required.
set -euo pipefail
umask 077
ulimit -c 0
[[ $(uname -s) == Darwin && $EUID != 0 && $# == 3 ]]
frontend=$1
include=$2
sdk=$3
here=$(cd "$(dirname "$0")" && pwd)
[[ -f "$frontend/XnuCpuMetalPlugin.mm" && -f "$include/xnu_m2v.h" && -d "$sdk" ]]
[[ -d "${TMPDIR:?}" ]]
tmp=$(mktemp -d "$TMPDIR/rx-queue.XXXXXXXX")
trap 'rm -f -- "$tmp"/{test.o,unused.s,queue}; rmdir -- "$tmp"' EXIT
flags=(-isysroot "$sdk" -mmacosx-version-min=26.0 -O1 -F"$sdk/System/Library/PrivateFrameworks")
if [[ ${RX_QUEUE_TSAN:-0} == 1 ]]; then flags+=(-fsanitize=thread -g0); fi
xcrun clang++ "${flags[@]}" -std=c++20 -fobjc-arc -fblocks -I"$frontend" -I"$include" \
    -c "$here/metal-queue-test.mm" -o "$tmp/test.o"
# Unrelated backend entry points are linked only in this test executable.
# Any accidental call must terminate the test. No method reports fake success.
xcrun nm -uj "$tmp/test.o" | LC_ALL=C awk -v cpu="$(uname -m)" '
BEGIN { print ".text" }
/^_xm2v_[[:alnum:]_]+$/ {
    print ".p2align 2"; print ".globl " $1; print $1 ":"
    if (cpu == "arm64") print "b _abort"
    else print "jmp _abort"
    n++
}
END { if (!n) exit 1 }
' >"$tmp/unused.s"
xcrun clang++ "${flags[@]}" "$tmp/test.o" "$tmp/unused.s" \
    -framework IOKit -framework Metal -framework Foundation -framework IOSurface -framework IOGPU \
    -o "$tmp/queue"
"$tmp/queue"
