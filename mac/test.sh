#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}"
mkdir -p "$OUT"
xcrun --sdk macosx clang -O2 -arch x86_64 -fobjc-arc -Wall -Wextra \
    -framework Cocoa -framework CoreGraphics -framework Metal mac/check.m -o "$OUT/ryxunx-check"
lipo "$OUT/ryxunx-check" -verify_arch x86_64
if [[ ${1:-} == --compile ]]; then exit 0; fi
run() {
    local rc=0
    "$OUT/ryxunx-check" "$1" > "$OUT/$1.txt" || rc=$?
    cat "$OUT/$1.txt"
    if [[ ${GITHUB_ACTIONS:-} == true ]]; then
        while read -r line; do printf '::notice title=Intel macOS::%s\n' "$line"; done < "$OUT/$1.txt"
    fi
    return "$rc"
}
if pgrep -x WindowServer >/dev/null; then
    echo '::notice title=WindowServer::running'
else
    echo '::warning title=WindowServer::process not visible on runner'
fi
run desktop || ui=$?
run metal || gpu=$?
if [[ ${gpu:-0} == 77 ]]; then
    echo 'Metal is unavailable on this machine. Hardware validation is still required.' >&2
    [[ ${1:-} == --probe ]] || exit 77
elif [[ ${gpu:-0} != 0 ]]; then exit "$gpu"; fi
exit "${ui:-0}"
