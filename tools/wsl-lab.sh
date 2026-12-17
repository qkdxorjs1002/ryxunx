#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Run only as the Debian lab owner. No system installation, no module
# loading on the host. The visible QEMU guest owns its ephemeral disks.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
[[ $EUID != 0 ]] || { echo 'The lab must run as an ordinary user.' >&2; exit 1; }
mode=${1:-linux}
export ACCEL=${2:-kvm}
export RX_LAB=${RX_LAB:-$HOME/ryxunx-lab}
lab=$RX_LAB
export ROOT=$lab/sysroot OUT=$lab/out XNU_SRC=$lab/xnu
if [[ -z ${KVER:-} && -e $lab/kernel-version ]]; then read -r KVER < "$lab/kernel-version"; fi
if [[ -z ${KVER:-} ]]; then
    images=("$ROOT"/boot/vmlinuz-*)
    [[ ${#images[@]} == 1 ]] || { echo 'Select a single guest kernel with KVER.' >&2; exit 1; }
    KVER=${images[0]##*/vmlinuz-}
fi
[[ $KVER =~ ^[a-zA-Z0-9+_.-]+$ ]] || { echo 'Invalid KVER.' >&2; exit 1; }
export KVER
export KDIR=$ROOT/usr/src/linux-headers-$KVER
[[ -f $ROOT/boot/vmlinuz-$KVER && -s $KDIR/Module.symvers ]] ||
    { echo 'No matching Debian lab. See docs/windows.ko.md.' >&2; exit 1; }
if [[ -d $lab/research/.git ]]; then export WORLD_SRC=$lab/research; fi
export PATH=$ROOT/usr/bin:$ROOT/usr/sbin:/usr/local/bin:/usr/bin:/usr/sbin:/bin:/sbin
export PYTHONPATH=$ROOT/usr/lib/python3/dist-packages
export LD_LIBRARY_PATH=$ROOT/usr/lib/x86_64-linux-gnu:$ROOT/usr/lib/x86_64-linux-gnu/pulseaudio
export QEMU_MODULE_DIR=$ROOT/usr/lib/x86_64-linux-gnu/qemu
export PKG_CONFIG_SYSROOT_DIR=$ROOT
export PKG_CONFIG_PATH=$ROOT/usr/lib/x86_64-linux-gnu/pkgconfig:$ROOT/usr/share/pkgconfig
export DISPLAY=:0 XDG_RUNTIME_DIR=$lab/runtime XDG_DATA_DIRS=$ROOT/usr/share:/usr/share
export GDK_BACKEND=x11 GTK_THEME=Adwaita GSETTINGS_BACKEND=memory
export FONTCONFIG_PATH=$ROOT/etc/fonts FONTCONFIG_FILE=$lab/fonts.conf
mkdir -p "$OUT" "$XDG_RUNTIME_DIR"
if [[ ${RX_DRIVERS:-0} == 1 ]]; then
    [[ $mode =~ ^(linux|portrait|check|gpu-air)$ ]] || exit 2
    bash tools/firmware.sh
    export RX_FIRMWARE="$lab/firmware"
fi
unset XNU_IMAGE RX_LINKED XNU_SHA256 XNU_DEVELOPMENT
if [[ ${3:-fixture} == kc ]]; then
    export XNU_IMAGE=$PWD/../local-media/BootKernelExtensions.kc
    [[ -f $XNU_IMAGE && ! -L $XNU_IMAGE ]] || { echo "Missing private KC" >&2; exit 1; }
elif [[ ${3:-fixture} == open ]]; then
    [[ $ACCEL == kvm && $mode =~ ^(linux|portrait|check|development|gpu-air)$ ]]
    [[ ${4:-} =~ ^[1-9][0-9]{0,19}$ && ${5:-} =~ ^[a-f0-9]{64}$ ]]
    export XNU_IMAGE=$lab/transfer/$4/kernel.compile-check XNU_SHA256=$5
    [[ -f $XNU_IMAGE && ! -L $XNU_IMAGE && $(realpath "$XNU_IMAGE") == "$XNU_IMAGE" ]]
    export RX_LINKED=1
fi
case $mode in
    attach-installer) exec python3 boot/attach.py ;;
    development)
        : "${XNU_IMAGE:?Missing local kernel}" "${XNU_SHA256:?Missing digest}"
        export XNU_DEVELOPMENT=$XNU_IMAGE CPU_PROFILE=host VCPUS=24
        exec bash boot/development.sh
        ;;
    installer|installer-check)
        opts=()
        if [[ $mode == installer-check ]]; then opts+=(--check); fi
        exec python3 tools/installer_media.py ../local-media "$OUT/installer.iso" "${opts[@]}"
        ;;
    media|media-check)
        flags=()
        if [[ $mode == media-check ]]; then flags+=(--offline); fi
        exec nice -n 15 python3 tools/prepare_media.py ../local-media \
            --seven "$ROOT/usr/lib/7zip/7z" "${flags[@]}"
        ;;
    probe)
        command -v qemu-system-x86_64 iasl python3 >/dev/null
        xwininfo -root >/dev/null
        [[ $ACCEL == tcg || ( -w /dev/kvm && -c /dev/kvm ) ]]
        echo "RX PASS user=$EUID display=WSLg accelerator=$ACCEL kernel=$KVER"
        if grep -q '^0::/ryxunx-vm$' /proc/self/cgroup; then
            echo "RX CPU max $(cat /sys/fs/cgroup/ryxunx-vm/cpu.max)"
        fi
        ;;
    check) exec bash tools/check.sh --vm ;;
    tahoe)
        [[ $ACCEL == kvm && -w /dev/kvm ]] || exit 1
        bash boot/build.sh
        export SYSTEM=recovery INSTALL_VM=1 CPU_PROFILE=intel-kvm VCPUS=4 PANEL=gpd60
        exec bash boot/run.sh
        ;;
    gpu-build|gpu|gpu-map) exec bash tools/wsl-gpu.sh "$mode" ;;
    gpu-air|gpu-air-build) exec bash tools/m2v.sh "$mode" ;;
    linux|portrait)
        export PANEL=landscape
        if [[ $mode == portrait ]]; then export PANEL=portrait; fi
        bash vm/build.sh
        exec bash vm/run.sh
        ;;
    *) echo "Unknown WSL lab mode" >&2; exit 2 ;;
esac
