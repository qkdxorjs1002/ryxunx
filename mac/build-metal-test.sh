#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The client and the Linux renderer must use one exact Metal bridge ABI.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
[[ $(uname -m) == x86_64 && $(uname -s) == Darwin && $EUID != 0 ]]
: "${RUNNER_TEMP:?requires an isolated Intel build directory}"
source sources.env
export GIT_NO_REPLACE_OBJECTS=1
[[ $(git -C upstream rev-parse HEAD) == "$XNULINUX_COMMIT" ]]
[[ -z $(git -C upstream status --porcelain --untracked-files=normal) ]]
work=$(mktemp -d "$RUNNER_TEMP/metal.XXXXXXXX")
pkg="$RUNNER_TEMP/ryxunx-metal"
bundle="$pkg/XnuCpuMetal.bundle"
mkdir -m700 "$pkg"
mkdir -p "$bundle/Contents/MacOS"
gpu="$PWD/upstream/gpu"
src="$gpu/xnu-cpu-metal/src"
bridge="$src/xnu-m2v-bridge/include"
sdk=$(xcrun --sdk macosx --show-sdk-path)
cp -R "$src/xnu-cpu-metal-bundle" "$work/frontend"
cp -R "$gpu/xnu-m2v-remote" "$work/wire"
# Do not silently return zero for unknown Objective-C selectors. Only the
# methods implemented by this exact upstream driver may pass a test.
python3 - "$work" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
shim=root/"frontend/XnuCpuMetalShim.h"
src=shim.read_text()
line="return class_addMethod((Class)cls, selector, (IMP)stub, method_getTypeEncoding(method));"
if src.count(line)!=1:
    raise SystemExit("Review upstream unsupported method handling")
shim.write_text(src.replace("stubbed %s", "unsupported %s").replace(line,"return NO;"))
# Limit the client to the single isolated virtual link even if it is
# launched with a different environment. Do not use a host network socket.
client=root/"wire/client.c"
src=client.read_text()
pre,rest=src.split("static bool xr_connect(void) {",1)
end=rest.index("    char *c = strrchr(addr, ':');")
client.write_text(pre+"""static bool xr_connect(void) {
    char addr[] = "198.51.100.1:8164";
"""+rest[end:])
PY
python3 "$work/wire/gen.py" "$bridge/xnu_m2v.h" >/dev/null
common=(-arch x86_64 -mmacosx-version-min=26.0 -isysroot "$sdk" -O2 -I"$bridge")
xcrun clang "${common[@]}" -std=gnu11 -I"$work/wire" -I"$gpu/xnu-drm" \
    -c "$work/wire/client.c" -o "$work/client.o"
cp "$work/frontend/Info.plist" "$bundle/Contents/"
xcrun clang++ "${common[@]}" -std=c++20 -fobjc-arc -fblocks -bundle \
    -F"$sdk/System/Library/PrivateFrameworks" -I"$work/frontend" \
    mac/metal-plugin.mm "$work/client.o" -framework Foundation -framework Metal \
    -framework IOKit -framework IOSurface -framework IOGPU \
    -o "$bundle/Contents/MacOS/XnuCpuMetal"
xcrun clang++ "${common[@]}" -std=c++20 -fobjc-arc -fblocks -Ivm/gpu \
    mac/metal-test.mm -framework Metal -framework AppKit -framework CoreGraphics \
    -framework IOKit -framework Foundation -o "$pkg/rxmetal"
for bin in "$bundle/Contents/MacOS/XnuCpuMetal" "$pkg/rxmetal"; do
    test "$(lipo -archs "$bin")" = x86_64
    if otool -L "$bin" | tail -n +2 | grep -Ev '^[[:space:]]+(/System/Library/|/usr/lib/)'; then
        echo 'Unexpected driver dependency' >&2
        exit 1
    fi
done
for code in "$bundle" "$pkg/rxmetal"; do
    codesign --force --sign - --timestamp=none "$code"
    codesign --verify --strict "$code"
done
# Check dyld and our entry point only. The isolated renderer is on the PC.
"$pkg/rxmetal" --load-only
echo 'RX PASS Intel Metal app and plug-in loaded'
