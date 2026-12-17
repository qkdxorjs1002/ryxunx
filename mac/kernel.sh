#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build Apple's open XNU tag in a disposable SDK copy. No install on the Mac.
set -euo pipefail
cd "$(dirname "$0")/.."
repo=$PWD
source sources.env
[[ $(uname -s) == Darwin ]] || { echo 'Requires Xcode and a macOS 26 SDK' >&2; exit 2; }
: "${OUT:=$PWD/build}"
: "${JOBS:=4}"
kernel_make() {
    # An XNU build can produce hundreds of MiB of interleaved compiler
    # output. Keep the full local stream on a private Mac. In Actions,
    # transmit bounded diagnostics and progress, never source listings.
    if [[ ${GITHUB_ACTIONS:-} != true ]]; then
        make -C src -j"$JOBS" "$@"
        return
    fi
    make -C src -j"$JOBS" "$@" 2>&1 | LC_ALL=C awk '
        NR%200000 == 0 {print "XNU build progress, " NR " messages processed"; fflush()}
        /:[0-9]+:[0-9]+: (fatal )?error: |^make(\[[0-9]+\])?: \*\*\*|^ld: (error:|symbol|library)|^Undefined symbols/ {
            if (++count<=25) {print "XNU " substr($0,1,360); fflush()}
        }
        END {print "XNU build stream processed " NR " messages"}
    '
}
case ${RX_DISKLESS_PROVIDER:=0} in
    0) ;;
    1) [[ -z ${KDKROOT:-} && -z ${TRUSTCACHE_HEADERS:-} && -z ${XNU_EXTRA_HEADERS:-} ]] ||
        { echo 'The open provider is for the private diskless DEVELOPMENT test only' >&2; exit 2; } ;;
    *) exit 2 ;;
esac
if [[ -n ${KDKROOT:-} ]]; then
    [[ -d "$KDKROOT/System/Library" && ${GITHUB_ACTIONS:-} != true ]] ||
        { echo 'KDK builds are local only. Set KDKROOT to a valid kit.' >&2; exit 2; }
fi
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
export XNU_SRC=${XNU_SRC:-$OUT/xnu}
work=$(mktemp -d "$OUT/kernel.XXXXXX")
echo "Build tree $work"
checkout() {
    git init -q "$work/$1"
    git -C "$work/$1" fetch --depth=1 "https://github.com/apple-oss-distributions/$1.git" "$2"
    git -C "$work/$1" checkout -q --detach "$2"
    [[ $(git -C "$work/$1" rev-parse HEAD) == "$2" ]]
}
if [[ -n ${RX_APPLE_INPUTS:-} ]]; then
    # Accept only the three pinned public source archives. No discovery
    # of other files in the input folder, and no fallback to another tag.
    bash tools/fetch.sh
    unpack_release() {
        local archive=$RX_APPLE_INPUTS/$1.tar.gz dst=$work/$2 hash=$3
        [[ -f $archive && ! -L $archive ]]
        [[ $(shasum -a 256 <"$archive" | awk '{print $1}') == "$hash" ]] ||
            { echo "Unexpected archive for $1" >&2; exit 2; }
        mkdir "$dst"
        tar -xf "$archive" -C "$dst" --strip-components=1
    }
    # Source tags xnu-12377.121.6, AvailabilityVersions-157.2, libdispatch-1542.100.32.
    unpack_release "$XNU_TAG" src 577f4a220304296332e28c802779e7b5e6a27a46812315aacf61c0269a03e12a
    unpack_release AvailabilityVersions AvailabilityVersions e903feb1c82e5ba24db19d43ecd75591d73eaa22855148b18a239749dceef156
    unpack_release libdispatch libdispatch ec62694a01efffb87cce7e66ee448a0f005b1a133eacb4237243bb0d25d4f429
    echo 'Verified three local release archives'
else
    bash tools/fetch.sh --xnu
    checkout AvailabilityVersions 149b1777f3e8c2133042d8e188f72e3adf6a7110
    checkout libdispatch 701f4d1a24ae9c6863901bbbb22624b7d1b87321
    mkdir "$work/src"
    git -C "$XNU_SRC" archive "$XNU_COMMIT" | tar -xf - -C "$work/src"
fi
# A matching development header tree, if supplied, always takes precedence.
for relative in CoreEntitlements/V2 CodeSignature; do
    if [[ -n ${XNU_EXTRA_HEADERS:-} && -d $XNU_EXTRA_HEADERS/$relative ]]; then
        ditto "$XNU_EXTRA_HEADERS/$relative" "$work/src/EXTERNAL_HEADERS/$relative"
    elif [[ ! -d "$work/src/EXTERNAL_HEADERS/$relative" ]]; then
        ditto "$repo/xnu/public-headers/$relative" "$work/src/EXTERNAL_HEADERS/$relative"
    fi
done
# Apple stopped including TrustCache in EXTERNAL_HEADERS. Use a matching
# header set supplied on the Mac when available. The fallback is Apple's
# last public set and can establish source compatibility only. Do not link
# a production KC against it without separate runtime ABI verification.
kernel_name=kernel.development
if [[ -n ${TRUSTCACHE_HEADERS:-} ]]; then
    test -f "$TRUSTCACHE_HEADERS/API.h"
    ditto "$TRUSTCACHE_HEADERS" "$work/src/EXTERNAL_HEADERS/TrustCache"
elif [[ ! -e "$work/src/EXTERNAL_HEADERS/TrustCache/API.h" ]]; then
    tc_rev=1b191cb58250d0705d8a51287127505aa4bc0789 # xnu-8796.141.3
    git init -q "$work/headers"
    git -C "$work/headers" fetch --depth=1 --filter=blob:none \
        https://github.com/apple-oss-distributions/xnu.git "$tc_rev"
    [[ $(git -C "$work/headers" rev-parse FETCH_HEAD) == "$tc_rev" ]]
    git -C "$work/headers" checkout -q "$tc_rev" -- EXTERNAL_HEADERS/TrustCache
    ditto "$work/headers/EXTERNAL_HEADERS/TrustCache" "$work/src/EXTERNAL_HEADERS/TrustCache"
    kernel_name=kernel.compile-check
    echo 'Compile test only. TrustCache runtime compatibility is unverified.'
fi
cp xnu/ryxunx_amd.h xnu/ryxunx_hosted.h xnu/ryxunx_cpu.inc xnu/ryxunx_clock.inc "$work/src/osfmk/i386/"
if [[ -n ${RX_X86_TREE:-} ]]; then
    [[ -n ${KDKROOT:-} && $kernel_name == kernel.development && $RX_DISKLESS_PROVIDER == 0 ]] || exit 2
    python3 mac/hosted.py "$work/src" "$RX_X86_TREE"
    # The hosted entry installs its syscall target through Linux, so
    # the standalone patch that initializes SYSENTER does not apply.
    for diff in xnu/amd-{cpuid,fpu,tsc}.patch; do
        patch -f -F 0 -p1 -d "$work/src/osfmk/i386" < "$diff"
    done
else
    for diff in xnu/amd-*.patch; do
        patch -f -p1 -d "$work/src/osfmk/i386" < "$diff"
    done
    patch -f -F 0 -p1 -d "$work/src/osfmk/i386" < xnu/hosted-machine.patch
    cp xnu/ryxunx_memory.inc linux/rx_memory.h "$work/src/osfmk/i386/"
    printf '\n#include "ryxunx_memory.inc"\n' >> "$work/src/osfmk/i386/i386_vm_init.c"
    cp xnu/ryxunx_local.inc "$work/src/osfmk/i386/"
    printf '\n#include "ryxunx_local.inc"\n' >> "$work/src/osfmk/i386/mp_desc.c"
    cp xnu/ryxunx_thread.inc linux/rx_thread.h "$work/src/osfmk/i386/"
    printf '\n#include "ryxunx_thread.inc"\n' >> "$work/src/osfmk/i386/pcb.c"
    cp xnu/ryxunx_io.h xnu/ryxunx_io.c upstream/xnu-patches/include/linux64_abi.h "$work/src/osfmk/i386/"
    cp xnu/ryxunx_power.c linux/rx_battery.h "$work/src/osfmk/i386/"
    patch -f -F 0 -p1 -d "$work/src" < xnu/hosted-io.patch
    {
        printf '\n'
        cat xnu/hosted-io.exports
    } >> "$work/src/config/Private.x86_64.MacOSX.exports"
    cp xnu/ryxunx_console.h xnu/ryxunx_console.inc "$work/src/osfmk/console/"
    patch -f -F 0 -p1 -d "$work/src/osfmk/console" < xnu/hosted-console.patch
    if [[ $RX_DISKLESS_PROVIDER == 1 ]]; then
        [[ $kernel_name == kernel.compile-check ]] || exit 2
        python3 mac/open_provider.py "$work/src" "$work/mbedtls"
    fi
fi
cd "$work"
if [[ -n ${RX_SDKROOT:-} ]]; then
    source_sdk=$(cd "$RX_SDKROOT" && pwd -P)
    version=$(/usr/bin/plutil -extract Version raw -o - "$source_sdk/SDKSettings.plist")
    [[ $version =~ ^26[.][0-9]+([.][0-9]+)?$ && -d $source_sdk/System/Library/Frameworks/Kernel.framework ]]
else
    source_sdk=$(cd "$(xcrun --sdk macosx --show-sdk-path)" && pwd -P)
    version=$(xcrun --sdk macosx --show-sdk-version)
fi
[[ $version == 26.* ]] || { echo "Expected SDK 26.x, found $version" >&2; exit 1; }
sdk=$work/MacOSX$version.sdk
platform=$(xcrun --sdk macosx --show-sdk-platform-path)
# Dereference only the top-level SDK alias. Xcode resolves platform tools
# against the installed SDK and reads the generated headers from our copy.
cp -cR "$source_sdk" "$sdk" || ditto "$source_sdk" "$sdk"
test -f "$sdk/SDKSettings.plist"
chmod -R u+w "$sdk"
# Only the generation tool is needed from AvailabilityVersions.
make -C AvailabilityVersions install CMAKE="$(command -v cmake)" NINJA="$(command -v ninja)"
mkdir -p "$sdk/usr/local/libexec"
ditto AvailabilityVersions/dst/usr/local/libexec "$sdk/usr/local/libexec"
export RC_DARWIN_KERNEL_VERSION=25.5.0
args=(SDKROOT="$sdk" SDKROOT_RESOLVED="$sdk" HOST_SDKROOT_RESOLVED="$source_sdk"
      SDKVERSION="$version" PLATFORMPATH="$platform" PLATFORM=MacOSX ARCH_CONFIGS=X86_64
      KERNEL_CONFIGS=DEVELOPMENT DO_CTFMERGE=0 BUILD_WERROR=0)
if [[ -n ${KDKROOT:-} ]]; then args+=("KDKROOT=$KDKROOT"); fi
if [[ -n ${RX_X86_TREE:-} ]]; then
    # The assembly and C views of the x86 selectors must agree.
    args+=(RC_NONARCH_CFLAGS="-DXNULINUX_X86=1" CFLAGS_EXTRA="-DXNULINUX_X86=1"
           RC_ProjectSourceVersion=12377.121.6 BUILD_LTO=0)
fi
kernel_make "${args[@]}" installhdrs
ditto src/BUILD/dst "$sdk"
xcodebuild -project libdispatch/libdispatch.xcodeproj -target libfirehose_kernel \
    -sdk macosx -configuration Release ARCHS=x86_64 VALID_ARCHS=x86_64 \
    HEADER_SEARCH_PATHS="$work/libdispatch $sdk/System/Library/Frameworks/Kernel.framework/PrivateHeaders $sdk/System/Library/Frameworks/Kernel.framework/Headers $sdk/usr/local/include/os $sdk/usr/local/include/firehose" \
    ONLY_ACTIVE_ARCH=NO CODE_SIGNING_ALLOWED=NO PRODUCT_NAME=firehose_kernel \
    DSTROOT="$work/firehose" install
ditto firehose/usr/local "$sdk/usr/local"
test -s "$sdk/usr/local/lib/kernel/libfirehose_kernel.a"
# The public SDK omits some Apple-internal search paths. Only pass paths
# present in this SDK. A required header that is absent still fails the build.
private="$sdk/System/Library/Frameworks/Kernel.framework/Versions/A/PrivateHeaders"
sdkflags=
platformflags=
for dir in "$sdk/usr/local/include/kernel" "$sdk/usr/local/include/iBoot" "$private/AppleFeatures"; do
    if [[ -d $dir ]]; then sdkflags="$sdkflags -I$dir"; fi
done
if [[ -d $private/platform ]]; then platformflags="-I$private/platform"; fi
if [[ -n ${KDKROOT:-} ]]; then
    # The command-line INCFLAGS_* override make's defaults. Also restore
    # the matching KDK paths from Apple's MakeInc.def when they exist.
    framework="$KDKROOT/System/Library/Frameworks/Kernel.framework"
    for dir in "$framework/PrivateHeaders" "$framework/Versions/A/PrivateHeaders" "$KDKROOT/System/Library/KernelSupport"; do
        if [[ -d $dir ]]; then sdkflags="$sdkflags -I$dir"; fi
    done
    for dir in "$framework/Headers/platform" "$framework/PrivateHeaders/platform" "$framework/Versions/A/PrivateHeaders/platform"; do
        if [[ -d $dir ]]; then platformflags="$platformflags -I$dir"; fi
    done
fi
kernel_make "${args[@]}" INCFLAGS_SDK="$sdkflags" INCFLAGS_PLATFORM="$platformflags"
kernel="$work/src/BUILD/obj/DEVELOPMENT_X86_64/kernel.development"
if [[ ! -f $kernel ]]; then
    kernel=$(find "$work/src/BUILD" -type f -name kernel.development -print -quit)
fi
test -s "$kernel"
lipo "$kernel" -verify_arch x86_64
xcrun nm -j "$kernel" >"$work/symbols"
if [[ -n ${RX_X86_TREE:-} ]]; then
    for sym in _xnulinux_host _vstart _kernel_bootstrap _bsd_init _dsmos_page_transform_hook; do
        grep -Fqx "$sym" "$work/symbols" || { echo "Missing hosted symbol $sym" >&2; exit 1; }
    done
    if grep -Eq '^(_rx_provider_ready|_rx_fki_io_activate)$' "$work/symbols"; then exit 1; fi
    mkdir "$OUT/hosted"
    cp "$kernel" "$OUT/hosted/kernel.development"
    echo "RX BUILT hosted AMD DEVELOPMENT kernel only"
    exit 0
fi
for sym in _rx_fki_cpu_init _rx_fki_clock_init _rx_fki_console_write _rx_fki_io_activate _rx_fki_battery_publish \
           _rx_fki_memory_init _pmap_free_pages _pmap_valid_page _pmap_next_page _pmap_next_page_hi _pmap_next_page_large \
        _rx_fki_cpu_geometry _rx_fki_bind_cpu _scdatas _cpu_data_ptr _cpu_number _rx_fki_chan_dispatch \
        _rx_fki_stack_init _rx_fki_thread_step _rx_fki_thread_yield _Switch_context _Thread_continue _kernel_stack_size; do
    grep -Fqx "$sym" "$work/symbols" || { echo "Missing XNU entry $sym" >&2; exit 1; }
done
while read -r sym; do
    grep -Fqx "$sym" "$work/symbols" || { echo "Missing XNU service $sym" >&2; exit 1; }
done <"$repo/xnu/hosted-io.exports"
echo '::notice title=Intel XNU services::Verified CPU, clock, console, channel notifications and thirteen driver calls'
if [[ $RX_DISKLESS_PROVIDER == 1 ]]; then
    grep -Fqx _rx_provider_ready "$work/symbols"
    grep -Fqx _rx_q35_discover "$work/symbols"
    grep -Fq RyxunxQ35Platform "$work/symbols"
    echo '::notice title=Open provider::Diskless test image with XNULinux provider and Mbed TLS'
elif grep -Eq '(_rx_provider_ready|_rx_q35_discover|RyxunxQ35Platform)' "$work/symbols"; then
    echo 'Unexpected diskless provider in normal kernel' >&2
    exit 1
fi
otool -hv "$kernel"
shasum -a 256 "$kernel"
if [[ ${GITHUB_ACTIONS:-} == true ]]; then
    python3 - "$kernel" <<'PY'
import os, struct, sys
with open(sys.argv[1], "rb") as stream:
    header = stream.read(32)
    magic, cpu, sub, typ, n, size = struct.unpack_from("<6I", header)
    print(f"::notice title=XNU link::Intel kernel bytes={os.fstat(stream.fileno()).st_size} magic={magic:#x} cpu={cpu:#x} type={typ} commands={n}")
    if magic == 0xfeedfacf and size < 16 << 20:
        data, pos = stream.read(size), 0
        for i in range(n):
            cmd, length = struct.unpack_from("<II", data, pos)
            if cmd == 25:
                name, va, vs, off, fs, maximum, initial = struct.unpack_from("<16s4QII", data, pos+8)
                if name.rstrip(bytes(1)) == b"__HIB":
                    print(f"::notice title=XNU HIB::size={vs} backed={fs} protection={initial}/{maximum}")
            elif cmd == 5:
                kind, count = struct.unpack_from("<II", data, pos+8)
                print(f"::notice title=XNU entry::thread size={length} kind={kind} words={count}")
            pos += length
PY
fi
mkdir -p "$OUT/intel"
cp "$kernel" "$OUT/intel/$kernel_name"
cd "$repo"
OUT="$OUT" bash tools/image.sh "$OUT/intel/$kernel_name"
echo "Built $OUT/intel/$kernel_name"
