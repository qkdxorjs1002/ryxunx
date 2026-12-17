#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Compile only the project's own MSL. No toolchain installation or export.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
[[ $(uname -s) == Darwin && $EUID != 0 ]] || exit 2
if [[ -n ${RX_SDKROOT:-} ]]; then
    sdk=$(cd "$RX_SDKROOT" && pwd -P)
else
    sdk=$(xcrun --sdk macosx --show-sdk-path)
fi
ver=$(/usr/bin/plutil -extract Version raw -o - "$sdk/SDKSettings.plist")
[[ $ver == 26.* ]] || { echo 'Select an original macOS 26 SDK.' >&2; exit 2; }
: "${OUT:=$HOME/ryxunx-build}"
mkdir -p "$OUT"
out=$(cd "$OUT" && pwd -P)
[[ $out != "$PWD" && $out != "$PWD/"* ]] || exit 2
work=$(mktemp -d "$out/metal.XXXXXXXX")
xcrun --sdk macosx metal -isysroot "$sdk" -mmacosx-version-min=26.0 -std=metal4.0 -O2 \
    -c mac/ryxunx.metal -o "$work/panel.air"
xcrun --sdk macosx metallib "$work/panel.air" -o "$work/panel.metallib"
cd "$work"
test "$(head -c 4 panel.metallib)" = MTLB
for name in ryx_words ryx_vertex ryx_fragment; do
    LC_ALL=C grep -aq "$name" panel.metallib
done
shasum -a 256 panel.metallib > SHA256SUMS
shasum -a 256 -c SHA256SUMS
echo "RX MSL compiled SDK=$ver stages=3"
cat SHA256SUMS
echo "Private output $work/panel.metallib"
