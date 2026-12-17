#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build native Intel IOKit objects in the private output directory without
# installing them. Host calls remain link dependencies.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
[[ $(uname -s) == Darwin ]] || { echo 'Requires Xcode on macOS' >&2; exit 2; }
: "${OUT:=$PWD/build}"
export XNU_SRC=${XNU_SRC:-$OUT/xnu}
mkdir -p "$OUT"
bash tools/fetch.sh --xnu
sdk=$(xcrun --sdk macosx --show-sdk-path)
version=$(xcrun --sdk macosx --show-sdk-version)
[[ $version == 26.* ]] || { echo 'Requires the macOS 26 SDK' >&2; exit 2; }
kernel=$sdk/System/Library/Frameworks/Kernel.framework/Headers
test -r "$kernel/IOKit/IOService.h" || { echo 'Missing Kernel.framework headers' >&2; exit 1; }
work=$(mktemp -d "$OUT/iokit.XXXXXX")
mkdir -p "$work/include/IOKit" "$work/families/IOKit" "$work/objects" "$work/ethernet/"{net,sys}
fetch_family() (
    name=$1
    revision=$2
    destination=$3
    git init -q "$destination"
    git -C "$destination" fetch --quiet --depth=1 "https://github.com/apple-oss-distributions/$name.git" "$revision"
    git -C "$destination" checkout -q --detach FETCH_HEAD
    test "$(git -C "$destination" rev-parse HEAD)" = "$revision"
)
fetch_family IONetworkingFamily bb910e2b458939f6b1f53c0fa6907f258b431ea4 "$work/include/IOKit/network"
fetch_family IOHIDFamily e31e90a24c27ad6cbe981650d12a1a4124065b03 "$work/hid"
# Prefer Tahoe SDK headers and fill absent includes from the corresponding
# Apple family sources. The private Ethernet slots require XNU's full KPI.
ln -s "$(cd "$work/hid/IOHIDFamily" && pwd)" "$work/families/IOKit/hid"
cp "$XNU_SRC/bsd/net/kpi_interface.h" "$work/ethernet/net/"
cp "$XNU_SRC/bsd/sys/kpi_mbuf.h" "$work/ethernet/sys/"
ln -s "$sdk/usr/include/TargetConditionals.h" "$work/include/TargetConditionals.h"
resource=$(xcrun --sdk macosx clang -print-resource-dir)
flags=(-arch x86_64 -isysroot "$sdk" -mmacosx-version-min=26.0
       -std=gnu++17 -mkernel -fapple-kext -DKERNEL=1 -D__APPLE_API_PRIVATE=1
       -ffreestanding -fno-exceptions -fno-rtti -fno-common -fno-builtin
       -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -msoft-float -O2
       -nostdinc -nostdinc++ -I"$work/include"
       -isystem "$kernel" -isystem "$resource/include" -idirafter "$work/families")
build() (
    set -e
    name=$1
    shift
    obj=$work/objects/$name.o
    if [[ $name == XnuEthernet ]]; then
        flags+=(-DKERNEL_PRIVATE=1 -I"$work/ethernet")
    fi
    src="upstream/kexts/$name/$name.cpp"
    if [[ $name == RyxunxPower ]]; then
        src=mac/drivers/RyxunxPower.cpp
        flags+=(-Ilinux)
    fi
    xcrun --sdk macosx clang++ "${flags[@]}" -c "$src" -o "$obj"
    xcrun lipo "$obj" -verify_arch x86_64
    xcrun nm -gj "$obj" >"$obj.exports"
    xcrun nm -uj "$obj" >"$obj.imports"
    grep -qx _native_kext_start "$obj.exports"
    grep -qx _native_kext_stop "$obj.exports"
    printf '%s\n' "$@" | LC_ALL=C sort >"$obj.expected"
    grep -E '^_(linux64_|ryxunx_)' "$obj.imports" | LC_ALL=C sort >"$obj.hostcalls"
    diff -u "$obj.expected" "$obj.hostcalls"
    echo "RX PASS $name x86_64 object, $# host calls"
)
# Report all independent compiler diagnostics in a single runner invocation.
rc=0
for driver in XnuDisk XnuInput XnuEthernet RyxunxPower; do
    case $driver in
        XnuDisk) calls=(_linux64_disk_size _linux64_disk_rw _linux64_disk_sync) ;;
        XnuInput) calls=(_linux64_input_read) ;;
        XnuEthernet) calls=(_linux64_net_send _linux64_net_recv) ;;
        RyxunxPower) calls=(_ryxunx_power_read) ;;
    esac
    set +e
    build "$driver" "${calls[@]}" >"$work/$driver.log" 2>&1
    status=$?
    set -e
    if ((status)); then
        sed -n '1,24p' "$work/$driver.log" >&2
        if [[ ${GITHUB_ACTIONS:-} == true ]]; then
            echo "::error title=$driver::$(grep -m1 'error:' "$work/$driver.log" || echo 'Object or host call check failed')"
        fi
        rc=1
    else
        tail -1 "$work/$driver.log"
        if [[ ${GITHUB_ACTIONS:-} == true ]]; then
            echo "::notice title=IOKit::$(tail -1 "$work/$driver.log")"
        fi
    fi
done
if ((rc)); then exit 1; fi
echo "Objects only in $work/objects. Linking and matching require a compatible kernel collection."
