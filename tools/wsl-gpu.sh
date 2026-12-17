#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Invoked under tools/wsl-lab.sh. This driver and the guest ICD are private
# to the lab. No driver registration in Windows, WSL or the target system.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${ROOT:?}" "${OUT:?}" "${RX_LAB:?}"
[[ $EUID != 0 && -c /dev/dxg && -r /usr/lib/wsl/lib/libd3d12.so ]] ||
    { echo 'Requires WSLg with a D3D12 GPU.' >&2; exit 1; }
repo=$PWD
d=$RX_LAB/dozen
version=26.3.1
digest=4e4e438eac7b840a9383988cbb7c08dad8041da544b9319fc26d319fa7348961
base=mesa-$version
export BISON_PKGDATADIR=$ROOT/usr/share/bison
export LD_LIBRARY_PATH=/usr/lib/wsl/lib:$LD_LIBRARY_PATH
export C_INCLUDE_PATH=$ROOT/usr/include CPLUS_INCLUDE_PATH=$ROOT/usr/include
icd=$d/install/share/vulkan/icd.d/dzn_icd.x86_64.json
guest=$d/virt-install/lib/libvulkan_virtio.so
build() {
    mkdir -p "$d"
    cd "$d"
    if [[ ! -f $base.tar.xz ]]; then
        curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 \
            "https://archive.mesa3d.org/$base.tar.xz" -o "$base.tar.xz.part"
        echo "$digest  $base.tar.xz.part" | sha256sum -c -
        mv "$base.tar.xz.part" "$base.tar.xz"
    fi
    echo "$digest  $base.tar.xz" | sha256sum -c -
    if [[ ! -d $base ]]; then
        tmp=$(mktemp -d "$d/src.XXXXXX")
        tar -C "$tmp" --strip-components=1 -xf "$base.tar.xz"
        mv "$tmp" "$base"
    fi
    if [[ ! -d virt-src ]]; then
        tmp=$(mktemp -d "$d/guest.XXXXXX")
        tar -C "$tmp" --strip-components=1 -xf "$base.tar.xz"
        local patches=("$repo"/upstream/gpu/venus/patches/*.patch)
        for file in "${patches[@]}"; do
            patch -d "$tmp" --batch --no-backup-if-mismatch -p1 < "$file"
        done
        # The patch set has context differences (e.g. the extra batch
        # argument to virtgpu_ioctl_resource_create_blob in 26.3.1).
        # Check the exact content and paths of every resulting source.
        actual=$(cd "$tmp"; export LC_ALL=C
            awk '/^\+\+\+ b\//{print substr($2,3)}' "${patches[@]}" |
                sort -u | xargs sha256sum | sha256sum)
        [[ ${actual%% *} == c2eab0b92db21ee1f604b6e4a29c48a41449e435ec5f95c88071fb5d82d3bf71 ]] ||
            { echo 'Unexpected Venus patch output' >&2; exit 1; }
        mkdir -p "$tmp/subprojects/venus-protocol-1.1.3"
        tar -C "$tmp/subprojects/venus-protocol-1.1.3" --strip-components=1 -xzf "$OUT/venus/proto.tgz"
        mv "$tmp" virt-src
    fi
    options=(--libdir=lib --buildtype=release --wrap-mode=nodownload
        -Dgallium-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled
        -Dgbm=disabled -Dllvm=disabled -Dvideo-codecs= -Dbuild-tests=false)
    meson setup build "$base" --prefix="$d/install" "${options[@]}" -Dvulkan-drivers=microsoft-experimental
    nice -n 10 ninja -j "${JOBS:-6}" -C build install
    meson setup virt-build virt-src --prefix="$d/virt-install" "${options[@]}" \
        -Dvulkan-drivers=virtio -Dopengl=false -Dgles1=disabled -Dgles2=disabled
    nice -n 10 ninja -j "${JOBS:-6}" -C virt-build install
    cd "$repo"
}
if [[ ${1:-} == gpu-build ]]; then
    # xnulinux's CPU-only stress test expects a software ICD. This setting
    # applies only to the server build and its own test process.
    VK_DRIVER_FILES="$ROOT/usr/share/vulkan/icd.d/lvp_icd.json" bash tools/gpu.sh
    build
fi
[[ -s $icd && -s $guest && -s $OUT/venus/install/lib/libvirglrenderer.so.1 ]] ||
    { echo 'Run Run-VM.cmd gpu-build once first.' >&2; exit 1; }
export VK_DRIVER_FILES=$icd GUEST_VENUS=$guest
export LD_LIBRARY_PATH=$d/install/lib:$LD_LIBRARY_PATH
summary=$(vulkaninfo --summary)
grep -Eq 'vendorID[[:space:]]*=[[:space:]]*0x1002' <<< "$summary"
grep -Eq 'deviceID[[:space:]]*=[[:space:]]*0x150e' <<< "$summary"
grep -E 'deviceName.*Radeon.*890M' <<< "$summary"
case ${1:-} in
    gpu-build)
        cc -I"$ROOT/usr/include" -O2 upstream/gpu/venus/test/compute.c -ldl -o "$d/compute"
        glslangValidator -V upstream/gpu/venus/test/compute.comp -o "$d/compute.spv"
        for i in 1 2 3; do
            timeout 30 "$d/compute" "$d/compute.spv" | tee "$d/native-$i.log"
            grep -E '^device: .*Radeon.*890M' "$d/native-$i.log"
            grep -F 'compute 4194304 elems: OK (0 bad)' "$d/native-$i.log"
        done
        echo 'RX PASS WSL-only Radeon compute x3'
        ;;
    tahoe-hosted|hosted-recovery)
        [[ ${ACCEL:-} == kvm && ${RX_HOSTED_VENUS:-0} == 1 && -s $XNU_IMAGE ]] || exit 2
        export LD_LIBRARY_PATH="$OUT/venus/install/lib:$LD_LIBRARY_PATH"
        export LIBGL_DRIVERS_PATH=$ROOT/usr/lib/x86_64-linux-gnu/dri
        export __EGL_VENDOR_LIBRARY_FILENAMES=$ROOT/usr/share/glvnd/egl_vendor.d/50_mesa.json
        exec bash hosted/run.sh "$1"
        ;;
    gpu-drm)
        [[ ${RX_LINKED:-0} == 1 && ${ACCEL:-kvm} == kvm ]] || exit 2
        bash tools/venus-submit.sh
        export GUEST_VENUS="$d/fki-icd/libvulkan_virtio.so"
        export RX_VENUS=1
        bash vm/build.sh
        export LD_LIBRARY_PATH="$OUT/venus/install/lib:$LD_LIBRARY_PATH"
        export LIBGL_DRIVERS_PATH=$ROOT/usr/lib/x86_64-linux-gnu/dri
        export __EGL_VENDOR_LIBRARY_FILENAMES=$ROOT/usr/share/glvnd/egl_vendor.d/50_mesa.json
        exec bash vm/run.sh
        ;;
    gpu|gpu-map)
        export GPU_TEST=raster
        if [[ $1 == gpu-map ]]; then export GPU_TEST=mapped; fi
        exec bash vm/venus.sh
        ;;
    *) exit 2 ;;
esac
