#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Diskless diagnostic for an identified DEVELOPMENT_X86_64 kernel. Only
# the ephemeral firmware and read-only boot FAT are attached. No Apple
# installer, writable target, Linux modules or user data are involved.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${ROOT:=/}" "${OUT:=$PWD/build}" "${XNU_SRC:=$OUT/xnu}"
: "${XNU_DEVELOPMENT:?Specify an independently built public XNU test kernel}"
: "${XNU_SHA256:?Supply the digest from the build notice}"
[[ $EUID != 0 && -w /dev/kvm && -r $XNU_DEVELOPMENT && -f $XNU_DEVELOPMENT &&
   ! -L $XNU_DEVELOPMENT && $XNU_SHA256 =~ ^[a-f0-9]{64}$ ]] || exit 2
case ${CPU_PROFILE:=host} in
    host) cpu=host,vmware-cpuid-freq=on,+invtsc,topoext=on ;;
    intel-kvm) cpu=Skylake-Client,vendor=GenuineIntel,vmware-cpuid-freq=on,+invtsc,-hle,-rtm,-pcid ;;
    *) exit 2 ;;
esac
case ${VCPUS:=24} in
    1) smp=1 ;;
    2|4|12|24) smp="$VCPUS,sockets=1,cores=$((VCPUS/2)),threads=2" ;;
    *) exit 2 ;;
esac
base=$OUT/boot
mkdir -p "$base"
work=$(mktemp -d "$base/dev.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
export OUT=$work ROOT XNU_SRC
cp -- "$XNU_DEVELOPMENT" "$work/kernel"
( cd "$work"; echo "$XNU_SHA256  kernel" | sha256sum -c - )
python3 - "$work/kernel" "$XNU_SHA256" <<'PY'
import sys
from pathlib import Path
from tools.unseal import validate
validate(Path(sys.argv[1]).read_bytes(),sys.argv[2])
PY
bash tools/image.sh "$work/kernel"
case ${KERNEL_FORMAT:=fileset} in
    standalone) export RX_ENTRY=development; image=$work/kernel ;;
    fileset)
        export RX_ENTRY=development-fileset
        image=$work/development.kc
        python3 boot/fileset.py "$work/kernel" --sha256 "$XNU_SHA256" --output "$image"
        "$OUT/inspect-xnu" "$image"
        ;;
    *) echo 'Expected KERNEL_FORMAT=standalone or fileset' >&2; exit 2 ;;
esac
mkdir -p "$work/boot"
bash boot/efi-build.sh
esp=$work/boot.fat
truncate -s 160M "$esp"
mkfs.fat -F32 "$esp"
mmd -i "$esp" ::/EFI ::/EFI/BOOT
mcopy -i "$esp" "$work/boot/BOOTX64.EFI" ::/EFI/BOOT/
mcopy -i "$esp" "$image" ::kernel
vmid=$(python3 -c 'import sys,uuid; u=uuid.uuid4(); open(sys.argv[1],"xb").write(u.bytes_le); print(u)' "$work/vmid")
mcopy -i "$esp" "$work/vmid" ::vmid
cp "$ROOT/usr/share/OVMF/OVMF_VARS_4M.fd" "$work/vars.fd"
log=$(mktemp "$base/public-$CPU_PROFILE-$VCPUS-$KERNEL_FORMAT.XXXXXX.log")
echo "Private open XNU test serial log $log"
unset INSTALL_VM RX_FRAME_DIR RX_POINTER
rc=0
timeout -k 5 "${SECONDS_LIMIT:-55}" qemu-system-x86_64 -nodefaults -no-user-config \
    -machine q35,accel=kvm -m 6G -smp "$smp" -cpu "$cpu" -no-reboot -nic none \
    -object rng-random,filename=/dev/urandom,id=rx-seed \
    -device virtio-rng-pci,rng=rx-seed,romfile= \
    -name "ryxunx | Public XNU | $CPU_PROFILE | $VCPUS CPUs" -display gtk,zoom-to-fit=on \
    -L "$ROOT/usr/share/qemu" -device VGA,vgamem_mb=32,romfile=,edid=on,xres=2560,yres=1600 \
    -drive "if=pflash,format=raw,readonly=on,file=$ROOT/usr/share/OVMF/OVMF_CODE_4M.fd" \
    -drive "if=pflash,format=raw,file=$work/vars.fd" -uuid "$vmid" \
    -drive "if=none,format=raw,file=$esp,id=esp,readonly=on" \
    -device virtio-blk-pci,drive=esp,romfile=,bootindex=1 \
    -acpitable "file=$work/boot/cpu.aml" -global ICH9-LPC.disable_s3=1 \
    -serial stdio -monitor none -qmp "unix:$work/monitor,server=on,wait=off" \
    2>&1 | python3 boot/observe.py "$work" "$image" | tee "$log" || rc=$?
echo "QEMU exit $rc"
if grep -aiqE 'panic\(|panic:|kernel panic|panic trap|unexpected kernel trap|ryxunx EFI error' "$log"; then
    echo 'RX FAIL development kernel stopped' >&2; exit 1
fi
grep -aq 'Darwin Kernel Version .*DEVELOPMENT_X86_64' "$log" ||
    { echo 'RX FAIL no open XNU kernel banner' >&2; exit 1; }
echo 'RX REACHED public XNU kernel banner, no root or userspace tested'
if [[ $rc == 124 ]]; then
    echo 'RX FAIL diskless test timed out after the kernel banner' >&2
fi
exit "$rc"
