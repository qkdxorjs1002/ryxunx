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
# One status/changed-page consumer per command buffer for both transports.
patch -f -s -p1 -F0 -d "$work/wire" <host/m2v-wait.patch
patch -f -s -p1 -F0 -d "$work/frontend" <mac/metal-queue.patch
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
import os
client=root/"wire/client.c"
src=client.read_text()
pre,rest=src.split("static bool xr_connect(void) {",1)
mode=os.environ.get("RX_TRANSPORT","iokit")
if mode=="iokit":
    # Keep only the native IOKit transport. Neither the environment nor
    # a configuration file can redirect system drawing to a TCP socket.
    body,after=rest.split("\n}",1)
    bridge=body.split("#ifdef __APPLE__",1)[1].split("#endif",1)[0]
    if (bridge.count("if (!e) {")!=1 or "IOServiceOpen(" not in bridge or
            "XNUDRM_CONNECT_TYPE" not in bridge or "#define XR_VERSION 7" not in
            (root/"wire/proto.h").read_text()):
        raise SystemExit("Review IOKit transport ABI")
    client.write_text(pre+"static bool xr_connect(void) {"+bridge.replace("if (!e) {","{")+"\n}"+after)
    # The Vulkan loader and ICD live in the Linux guest. Metal.framework
    # opens the same device as the explicit probe. Keep the upstream
    # singleton and lock, do not search for a local software ICD.
    front=root/"frontend/XnuCpuMetalPlugin.mm"
    head,tail=front.read_text().split("- (id)initWithAcceleratorPort:(unsigned)port {",1)
    locked,rest=tail.split("    Dl_info info = {};",1)
    if "if (gSingletonDevice) return gSingletonDevice;" not in locked or not rest.rstrip().endswith("@end"):
        raise SystemExit("Review Intel Metal entry point")
    front.write_text(head+"- (id)initWithAcceleratorPort:(unsigned)port {"+locked+"""
    if (!port || !IOObjectConformsTo(port, "XnuCpuMetalAccelerator")) return nil;
    id device=xnu_cpu_metal_open_device_direct(nullptr, nullptr, nullptr, nullptr, port);
    if (device) xcmCapsToRegistry(port, "ryxunx-iokit-m2v-v7");
    return device;
}
@end
""")
elif mode=="cable":
    end=rest.index("    char *c = strrchr(addr, ':');")
    client.write_text(pre+"""static bool xr_connect(void) {
    char addr[] = "198.51.100.1:8164";
"""+rest[end:])
else:
    raise SystemExit("Unknown Metal test transport")
PY
TMPDIR="$work" /bin/bash mac/test-metal-queue.sh "$work/frontend" "$bridge" "$sdk"
python3 "$work/wire/gen.py" "$bridge/xnu_m2v.h" >/dev/null
common=(-arch x86_64 -mmacosx-version-min=26.0 -isysroot "$sdk" -O2 -I"$bridge")
xcrun clang "${common[@]}" -std=gnu11 -I"$work/wire" -I"$gpu/xnu-drm" \
    -c "$work/wire/client.c" -o "$work/client.o"
if [[ ${RX_TRANSPORT:-iokit} == iokit ]]; then
    # Darwin nm -u can emit a bare symbol. Compare complete names.
    xcrun nm -uj "$work/client.o" >"$work/imports"
    grep -Fxq '_IOServiceOpen' "$work/imports" ||
        { echo 'error: missing IOKit client entry point' >&2; exit 1; }
    if grep -Eq '^_(connect|socket|getaddrinfo)$' "$work/imports"; then
        echo 'error: unexpected network transport in IOKit object' >&2
        exit 1
    fi
    echo 'RX VERIFIED IOKit device opener without network discovery'
fi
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
