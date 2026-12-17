#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Private M-series or Intel cross-build. Never installs anything, runs the
# product, uploads remotely or writes inside an existing build or SDK.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
[[ $(uname -s) == Darwin && $EUID != 0 && -z ${GITHUB_ACTIONS:-} ]] || {
    echo 'Use a regular account on a local Mac.' >&2; exit 2;
}
[[ $# == 2 && $1 == /* && -f $1 && ! -L $1 && $2 == /* ]] || {
    echo 'Usage: bash mac/build-hosted.sh /absolute/25G429.dmg /absolute/private-build-parent' >&2
    exit 2
}
dmg=$1
parent=$(python3 -B - "$2" <<'PY'
from pathlib import Path
from mac.hosted_collection import outside
import sys
p = outside(Path(sys.argv[1]))
if any(c.isspace() for c in str(p)):
    raise SystemExit("XNU make requires a path without spaces")
print(p)
PY
)
mkdir -p "$parent"
work=$(mktemp -d "$parent/ryxunx.XXXXXXXX")
echo "Private work directory $work"
mkdir "$work"/{tmp,cache}
export TMPDIR="$work/tmp/" XDG_CACHE_HOME="$work/cache" CLANG_MODULE_CACHE_PATH="$work/cache/clang"
export GIT_TERMINAL_PROMPT=0 GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_NO_REPLACE_OBJECTS=1 PYTHONDONTWRITEBYTECODE=1 RX_HOSTED_SYSTEM=25G429
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
export RX_SDKROOT=${RX_SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}
export JOBS=${JOBS:-8}
[[ $JOBS =~ ^[1-9][0-9]?$ ]]
python3 mac/kdk.py check-host
python3 -B - "$dmg" <<'PY'
from pathlib import Path
from mac.hosted_collection import IMAGE_BYTES, IMAGE_SHA, outside, digest
import sys
p = outside(Path(sys.argv[1]))
if p.stat().st_size != IMAGE_BYTES or digest(p) != IMAGE_SHA:
    raise SystemExit("The selected KDK image does not match build 25G429")
PY
pin() (
    repo=$1 rev=$2 destination=$3
    git init -q "$destination"
    cd "$destination"
    git remote add origin "https://github.com/$repo.git"
    git -c core.hooksPath=/dev/null fetch --quiet --no-tags --depth=1 --filter=blob:none origin "$rev"
    test "$(git rev-parse 'FETCH_HEAD^{commit}')" = "$rev"
)
checkout() (
    pin "$@"
    git -C "$3" -c core.hooksPath=/dev/null checkout -q --detach "$2"
    test "$(git -C "$3" rev-parse HEAD)" = "$2"
)
# Use a complete local reference set when supplied. When fetching, only
# materialize the source paths used here. Do not run downstream build scripts.
if [[ -n ${RX_HOSTED_TREE:-} || -n ${RX_HID_TREE:-} || -n ${RX_WIFI_TREE:-} ]]; then
    tree=${RX_HOSTED_TREE:?}
    wifi=${RX_WIFI_TREE:?}
    hid=${RX_HID_TREE:?}
    [[ $tree == /* && $wifi == /* && $hid == /* ]]
else
    tree="$work/port"
    wifi="$work/wifi"
    hid="$work/hid"
    port=b2245ce0ce368e4dff0bb647c91011202e8a130a
    airport=83c423ec5e9791d4f0a5a42cc97e98133642230a
    mkdir "$tree" "$wifi"
    pin Dippy1234/xnulinux-intel "$port" "$work/port-src"
    git -C "$work/port-src" archive "$port" x86/include x86/xnu-build/patches x86/kcgen/kcgen.py \
        x86/kexts/{XnuPlatform,XnuDisk,XnuHID,XnuDisplay,XnuEthernet,XnuBattery,XnuBluetooth,XnuDrm,XnuCpuMetal} \
        kexts/XnuEthernet/XnuEthernet.cpp gpu/xnu-drm/xnudrm_proto.h | tar -xf - -C "$tree"
    git -C "$work/port-src" archive "$port" x86/kexts/XnuWiFi | tar -xf - -C "$wifi"
    pin laobamac/itlwm "$airport" "$work/airport-src"
    git -C "$work/airport-src" archive "$airport" include/Airport | tar -xf - -C "$wifi"
    checkout apple-oss-distributions/IOHIDFamily e31e90a24c27ad6cbe981650d12a1a4124065b03 "$hid"
    checkout apple-oss-distributions/IONetworkingFamily bb910e2b458939f6b1f53c0fa6907f258b431ea4 "$wifi/network"
fi

if [[ -n ${RX_KERNEL:-} || -n ${RX_OBJECTS:-} ]]; then
    # Reuse *only* a build made locally by the operator. Compile recipes
    # inside a foreign object directory are untrusted compiler arguments.
    kernel=${RX_KERNEL:?}
    objects=${RX_OBJECTS:?}
    [[ $kernel == /* && $objects == /* && -s $kernel && -d $objects ]]
else
    # Keep the upstream checkout and SDK copy under the private work root.
    mkdir "$work/src"
    tar -cf - sources.env mac xnu linux tools hosted boot | tar -xf - -C "$work/src"
    (cd "$work/src" && python3 -u mac/kdk.py build --hosted "$tree/x86" --out "$work/xnu") \
        >"$work/kernel.log" 2>&1 || { echo 'See kernel.log in the private work directory.' >&2; exit 1; }
    kernels=("$work"/xnu/intel-tahoe-*/hosted/kernel.development)
    roots=("$work"/xnu/intel-tahoe-*/kernel.*/src/BUILD/obj/DEVELOPMENT_X86_64)
    [[ ${#kernels[@]} == 1 && ${#roots[@]} == 1 && -s ${kernels[0]} && -d ${roots[0]} ]]
    kernel=${kernels[0]}
    objects=${roots[0]}
fi
python3 -B - "$kernel" <<'PY'
from pathlib import Path
from mac.hosted_collection import verify_kernel
import sys
verify_kernel(Path(sys.argv[1]))
PY
python3 mac/hosted_kexts.py "$tree" "$objects" "$work/drivers" --hid "$hid" --wifi "$wifi" \
    --drivers XnuPlatform XnuDisk XnuHID XnuDisplay XnuEthernet XnuBattery XnuBluetooth XnuDrm XnuCpuMetal XnuWiFi \
    >"$work/drivers.log" 2>&1 || { echo 'See drivers.log in the private work directory.' >&2; exit 1; }
python3 mac/hosted_collection.py --tree "$tree" --kernel "$kernel" --drivers "$work/drivers" \
    --dmg "$dmg" --out "$work/collection"
echo "Private VM input $work/collection/BootKC.kc"
