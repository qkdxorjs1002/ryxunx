#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Dedicated on-screen virtio-gpu diagnostic. This path does not run Metal.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${ROOT:=/}" "${OUT:=$PWD/build}" "${KVER:=$(uname -r)}"
: "${OVMF:=$ROOT/usr/share/OVMF}" "${KERNEL:=$ROOT/boot/vmlinuz-$KVER}"
: "${VK_DRIVER_FILES:?Select an explicit host Vulkan ICD}"
test -r "$KERNEL"
[[ -w /dev/kvm ]] || exit 1
bash tools/fetch.sh
mkdir -p "$OUT"
tmp=$(mktemp -d "$OUT/venus-vm.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
stage=$tmp/root
mkdir -p "$stage"/{lib,lib64,drivers.d,dev,sys,proc,run,bin,sbin,tmp}
cp "$(command -v busybox)" "$stage/bin/busybox"
cp vm/venus-init "$stage/init"
chmod 755 "$stage/init"
lib=$ROOT/usr/lib/x86_64-linux-gnu
cp -L "$lib/libvulkan.so.1" "${GUEST_VENUS:-$lib/libvulkan_virtio.so}" "$stage/lib/"
cp -L /lib64/ld-linux-x86-64.so.2 "$stage/lib64/"
printf '%s\n' '{"file_format_version":"1.0.0","ICD":{"library_path":"/lib/libvulkan_virtio.so","api_version":"1.3.0"}}' >"$stage/virtio.json"
cc -I"$ROOT/usr/include" -O2 upstream/gpu/venus/test/compute.c -ldl -o "$stage/compute"
glslangValidator -V upstream/gpu/venus/test/compute.comp -o "$stage/compute.spv"
cc -std=c11 -O2 -Wall -Wextra -Werror -I"$ROOT/usr/include" vm/gpu/raster.c \
    -L"$lib" -lvulkan -o "$stage/raster"
glslangValidator -V vm/gpu/cover.vert -o "$stage/cover.spv"
glslangValidator -V vm/gpu/check.frag -o "$stage/check.spv"
case ${GPU_TEST:-mapped} in
    mapped|raster) echo "${GPU_TEST:-mapped}" > "$stage/mode" ;;
    *) echo "GPU_TEST must be mapped or raster" >&2; exit 2 ;;
esac
ldd "$stage/compute" "$stage/raster" "$stage"/lib/libvulkan* | awk '$2=="=>" && $3 ~ /^\// {print $3}' | sort -u > "$tmp/libs"
while read -r file; do cp -L "$file" "$stage/lib/"; done < "$tmp/libs"
for mod in virtio_pci virtio_gpu; do
    modprobe -d "$ROOT" -S "$KVER" --ignore-install --show-depends "$mod"
done | awk '$1=="insmod" && !seen[$2]++ {print $2}' >"$tmp/order"
: >"$stage/drivers"
while read -r file; do
    name=${file##*/}
    dest="/drivers.d/${name%.ko*}.ko"
    case "$file" in
        *.ko.xz) xz -dc "$file" ;;
        *.ko.zst) zstd -dq -c "$file" ;;
        *.ko.gz) gzip -dc "$file" ;;
        *.ko) cat "$file" ;;
        *) exit 1 ;;
    esac > "$stage$dest"
    echo "$dest" >>"$stage/drivers"
done < "$tmp/order"
(cd "$stage" && find . -print0 | LC_ALL=C sort -z | cpio --quiet --null -o --owner=0:0 --format=newc | gzip -1) > "$tmp/initramfs.gz"
cp "$OVMF/OVMF_VARS_4M.fd" "$tmp/vars.fd"
log=$(mktemp "$OUT/venus-vm.${GPU_TEST:-mapped}.XXXXXX.log")
echo "Venus guest log $log"
export LD_LIBRARY_PATH="$OUT/venus/install/lib:$LD_LIBRARY_PATH"
export LIBGL_DRIVERS_PATH="$lib/dri"
export __EGL_VENDOR_LIBRARY_FILENAMES="$ROOT/usr/share/glvnd/egl_vendor.d/50_mesa.json"
timeout -k 5 130 qemu-system-x86_64 -nodefaults -no-user-config \
    -machine q35,accel=kvm,memory-backend=mem \
    -object memory-backend-memfd,id=mem,size=3G,share=on -m 3G -cpu host -smp 4 \
    -drive "if=pflash,format=raw,readonly=on,file=$OVMF/OVMF_CODE_4M.fd" \
    -drive "if=pflash,format=raw,file=$tmp/vars.fd" \
    -L "$ROOT/usr/share/qemu" -name 'ryxunx | Venus | Radeon 890M' \
    -display gtk,gl=on,zoom-to-fit=on -serial stdio -monitor none -no-reboot \
    -device virtio-vga-gl,hostmem=512M,blob=on,venus=on,romfile= \
    -kernel "$KERNEL" -initrd "$tmp/initramfs.gz" \
    -append 'console=tty0 console=ttyS0,115200 panic=1 oops=panic loglevel=5' \
    2>&1 | tr -d '\r' | tee "$log"
grep -Fqx "RX PASS Venus Radeon 890M ${GPU_TEST:-mapped} x3" "$log"
! grep -E 'BUG:|Kernel panic|WARNING: CPU:|RX FAIL' "$log"
