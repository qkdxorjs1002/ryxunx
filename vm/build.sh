#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
export OUT=${OUT:-$PWD/build}
export KVER=${KVER:-$(uname -r)}
export ROOT=${ROOT:-/}
export KDIR=${KDIR:-$ROOT/lib/modules/$KVER/build}
bash tools/modules.sh
bash tools/display.sh
[[ $(modinfo -F vermagic "$OUT/modules/fki.ko") == "$KVER "* ]] || { echo "Kernel ABI mismatch" >&2; exit 1; }
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
stage=$(mktemp -d "$OUT/stage.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT
mkdir -p "$stage"/{bin,sbin,dev,proc,sys,tmp,drivers.d,run}
mkdir -p "$stage/lib/firmware/ryxunx"
cp "$OUT/pe/platform.bin" "$stage/lib/firmware/ryxunx/platform"
cp "$(command -v busybox)" "$stage/bin/busybox"
if readelf -l "$stage/bin/busybox" | grep -q INTERP; then echo "Need busybox-static" >&2; exit 1; fi
cp vm/init "$stage/init"
chmod 755 "$stage/init"
cp "$OUT"/modules/{fki,rx_test,rx_pm_test,rx_net_test,rx_machine_test}.ko "$stage/"
cp "$OUT/xnu-ko/rx_stage.ko" "$stage/"
if [[ -n ${XNU_IMAGE:-} ]]; then
    "$OUT/inspect-xnu" "$XNU_IMAGE"
    mkdir -p "$stage/lib/firmware/ryxunx"
    cp "$XNU_IMAGE" "$stage/lib/firmware/ryxunx/kernel"
    if [[ ${RX_LINKED:-0} == 1 ]]; then
        (cd "$stage/lib/firmware/ryxunx" && echo "$XNU_SHA256  kernel" | sha256sum -c -)
        touch "$stage/linked"
        if grep -Fqx '#define RX_HAS_CONSOLE 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/console-enabled"
        fi
        if grep -Fqx '#define RX_HAS_MACHINE 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/machine-enabled"
        fi
        if grep -Fqx '#define RX_HAS_IO 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/io-enabled"
        fi
        if grep -Fqx '#define RX_HAS_CHANNEL 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/chan-enabled"
        fi
        if grep -Fqx '#define RX_HAS_BATTERY 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/darwin-battery"
        fi
        if grep -Fqx '#define RX_HAS_MEMORY 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/darwin-memory"
        fi
        if grep -Fqx '#define RX_HAS_LOCAL 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/darwin-local"
        fi
        if grep -Fqx '#define RX_HAS_THREADS 1' "$OUT/modules/rx_linked.h"; then
            touch "$stage/darwin-threads"
        fi
    fi
    echo 'Private VM image includes a local XNU kernel. Do not distribute.'
fi
iasl -p "$OUT/battery" vm/battery.asl
cp "$OUT/ryxunx-vt" "$stage/"
mkdir -p "$stage/lib64" "$stage/lib"
cp -L /lib64/ld-linux-x86-64.so.2 "$stage/lib64/"
cp vm/radios.sh vm/ble.sh "$stage/"
mkdir -p "$stage/opt/iproute2"
cp -L "$(command -v ip)" "$stage/opt/iproute2/ip"
mkdir -p "$stage/lib/firmware"
for file in regulatory.db regulatory.db.p7s; do
    path="$ROOT/lib/firmware/$file"
    [[ -f $path ]] || path="$path-upstream"
    cp -L "$path" "$stage/lib/firmware/$file"
done
for tool in iw hostapd wpa_supplicant wpa_cli btvirt btmgmt; do
    cp "$(command -v "$tool")" "$stage/bin/$tool"
done
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Ilinux -isystem "$ROOT/usr/include" \
    vm/gatt.c -L"$ROOT/usr/lib/x86_64-linux-gnu" -lbluetooth -o "$stage/gatt"
# Resolve only freshly built programs and trusted distribution binaries.
ldd "$stage/ryxunx-vt" "$stage/opt/iproute2/ip" "$stage/gatt" "$stage/bin/"{iw,hostapd,wpa_supplicant,wpa_cli,btvirt,btmgmt} |
    awk '$2 == "=>" && $3 ~ /^\// {print $3}' | sort -u > "$stage/libraries"
while read -r path; do cp -L "$path" "$stage/lib/"; done < "$stage/libraries"
rm "$stage/libraries"
bash vm/diagnostics.sh "$stage"
for tool in pattern input touch; do
    cc -std=gnu11 -O2 -Wall -Wextra -Werror -static "vm/$tool.c" -o "$stage/$tool"
done
printf 01234567 >"$stage/fixture"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -static vm/service.c -o "$stage/service"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -static xnu/xsave_test.c -o "$stage/xsave-test"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -static xnu/development/madt_test.c -o "$stage/madt-test"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -static host/panel_test.c -o "$stage/panel-test" $(pkg-config --cflags --libs --static libdrm)
extra=()
if [[ ${RX_VENUS:-0} == 1 ]]; then
    grep -Fqx '#define RX_HAS_HOSTCALL 1' "$OUT/modules/rx_linked.h" ||
        { echo "This test needs an Intel build containing linux64_hostcall" >&2; exit 2; }
    [[ ${RX_LINKED:-0} == 1 && -f $stage/linked && -s ${GUEST_VENUS:-} ]] || exit 2
    bash vm/gpu/build-drm.sh "$stage"
    extra+=(virtio_pci)
fi
if [[ ${RX_M2V:-0} == 1 ]]; then
    : "${M2V:?Missing local Metal bridge}"
    cp "$M2V/client" "$stage/bridge-client"
    cp "${RX_METALLIB:-$M2V/fixture/panel.metallib}" "$stage/panel.metallib"
    if [[ -n ${RX_METALLIB:-} ]]; then
        printf '%s  /panel.metallib\n' "$RX_MSL_SHA" >"$stage/panel.sha256"
        (cd "$stage"; echo "$RX_MSL_SHA  panel.metallib" |sha256sum -c --status)
    fi
    extra+=(virtio_pci virtio_console)
fi
if [[ ${RX_DRIVERS:-0} == 1 ]]; then
    : "${RX_FIRMWARE:?Prepare a private firmware cache with tools/firmware.sh}"
    python3 tools/devices.py "$ROOT" "$KVER" "$RX_FIRMWARE" "$stage"
    while read -r target; do
        [[ $target =~ ^[a-z0-9_]+$ ]] || exit 2
        extra+=("$target")
    done < "$stage/driver-targets"
fi
# Resolve against the guest kernel, never WSL's running kernel.
for driver in nvme e1000e xhci_pci usbhid hid_generic evdev uinput virtio_gpu bochs mac80211_hwsim \
              algif_hash algif_skcipher cmac ecb ccm aes_generic hci_vhci ac battery button "${extra[@]}"; do
    modprobe -d "$ROOT" -S "$KVER" --ignore-install --show-depends "$driver"
done | awk '$1 == "insmod" && !seen[$2]++ {print $2}' > "$stage/order"
: > "$stage/drivers"
while read -r path; do
    base=${path##*/}
    dest="/drivers.d/${base%.ko*}.ko"
    case "$path" in
        *.ko.xz) xz -dc "$path" ;;
        *.ko.zst) zstd -dq -c "$path" ;;
        *.ko.gz) gzip -dc "$path" ;;
        *.ko) cat "$path" ;;
        *) echo "Unknown module format $path" >&2; exit 1 ;;
    esac > "$stage$dest"
    echo "$dest" >> "$stage/drivers"
done < "$stage/order"
rm "$stage/order"
(cd "$stage" && find . -path ./run/metal -prune -o -print0 | LC_ALL=C sort -z | cpio --quiet --null -o --owner=0:0 --format=newc | gzip -1) >"$OUT/initramfs.gz.tmp"
mv "$OUT/initramfs.gz.tmp" "$OUT/initramfs.gz"
