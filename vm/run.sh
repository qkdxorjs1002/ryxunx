#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${ROOT:=/}" "${KVER:=$(uname -r)}" "${OUT:=$PWD/build}"
: "${OVMF:=$ROOT/usr/share/OVMF}" "${ACCEL:=kvm}"
: "${KERNEL:=$ROOT/boot/vmlinuz-$KVER}"
: "${RAM:=6144}" "${CORES:=12}" "${THREADS:=2}"
case ${PANEL:=landscape} in
    landscape) physical=2560x1600 ;;
    portrait) physical=1600x2560 ;;
    *) echo 'PANEL must be landscape or portrait' >&2; exit 1 ;;
esac
export PANEL
case ${VIDEO:=bochs} in
    bochs) video=VGA,vgamem_mb=32,edid=on,romfile= ;;
    virtio) video=virtio-gpu-pci ;;
    *) echo 'VIDEO must be bochs or virtio' >&2; exit 1 ;;
esac
case $ACCEL in
  kvm) cpu=host
       [[ -w /dev/kvm ]] || { echo 'Need /dev/kvm access or explicitly set ACCEL=tcg' >&2; exit 1; }
       if grep -qw topoext /proc/cpuinfo; then cpu=host,topoext=on; fi ;;
  tcg) cpu=max ;;
  *) echo 'ACCEL must be kvm or tcg' >&2; exit 1 ;;
esac
test -r "$KERNEL" && test -s "$OUT/initramfs.gz" || { echo "Missing kernel or initramfs" >&2; exit 1; }
tmp=$(mktemp -d "$OUT/qemu.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
python3 vm/testdisk.py "$tmp/disk.raw"
cp "$OVMF/OVMF_VARS_4M.fd" "$tmp/vars.fd"
log=$tmp/test.log
kernel_log=$tmp/kernel.log
rc=0
timeout --kill-after=5 150 qemu-system-x86_64 -nodefaults -no-user-config \
    -machine "q35,accel=$ACCEL" -cpu "$cpu" -smp "sockets=1,cores=$CORES,threads=$THREADS" -m "$RAM" \
    -smbios type=1,product=ryxunx-fki-test \
    -global ICH9-LPC.disable_s3=0 -acpitable "file=$OUT/battery.aml" \
    -drive "if=pflash,format=raw,readonly=on,file=$OVMF/OVMF_CODE_4M.fd" \
    -drive "if=pflash,format=raw,file=$tmp/vars.fd" \
    -L "$ROOT/usr/share/qemu" -name 'ryxunx | x86_64 | GPD validation' \
    -display gtk,zoom-to-fit=on -serial "file:$kernel_log" -serial stdio -monitor none -no-reboot \
    -qmp "unix:$tmp/monitor,server=on,wait=off" \
    -device "$video,xres=2560,yres=1600" -device qemu-xhci,id=usb \
    -device usb-kbd,bus=usb.0 -device usb-tablet,bus=usb.0 \
    -drive "if=none,format=raw,id=nv,file=$tmp/disk.raw,readonly=on" -device nvme,drive=nv,serial=RYXUNX-TEST \
    -netdev user,id=lan,restrict=on -device e1000e,netdev=lan,romfile= \
    -kernel "$KERNEL" -initrd "$OUT/initramfs.gz" \
    -append "console=tty0 console=ttyS0,115200 video=Virtual-1:${physical}MR@144e net.ifnames=0 oops=panic panic=1 loglevel=6" \
    2>&1 | python3 vm/observe.py "$tmp" | tr -d '\r' | tee "$log" || rc=$?
[[ -f $kernel_log ]] || { echo 'Missing kernel console' >&2; exit 1; }
tr -d '\r' < "$kernel_log" >"$tmp/kernel.clean"
mv "$tmp/kernel.clean" "$OUT/guest-kernel.log"
mv "$log" "$OUT/guest.log"
log=$OUT/guest.log
if ((rc)); then tail -30 "$OUT/guest-kernel.log" >&2; exit "$rc"; fi
grep -Fq 'reboot: Power down' "$OUT/guest-kernel.log"
grep -Fqx 'RX PASS scanout=2560x1600 pixels=6' "$log"
grep -Fqx 'RX PASS usb-input=tablet+keyboard' "$log"
grep -Fqx 'RX PASS touch=direct-press-release' "$log"
[[ $(grep -c '^RX PASS xnu0 ARP' "$log") == 2 ]]
grep -Fqx 'RX END OK' "$log"
[[ $(grep -c '^RX PASS fki ' "$log") == 2 ]]
grep -Fqx 'RX PASS reload' "$log"
grep -Fqx 'RX PASS rejected-corrupt-platform' "$log"
[[ $(grep -c '^RX PASS FKI separate-space' "$log") == 2 ]]
[[ $(grep -c '^RX PASS XNU SecureDT cpus=' "$log") == 2 ]]
[[ $(grep -c '^RX PASS FKI platform clock' "$log") == 2 ]]
[[ $(grep -c '^RX PASS diagnostics zip=2 mode=0600' "$log") == 2 ]]
grep -Fqx 'RX PASS guest-s3-resume' "$log"
grep -Fqx 'RX PASS post-resume display+input' "$log"
if [[ -n ${XNU_IMAGE:-} ]]; then
    [[ $(grep -c '^RX PASS Intel Mach-O staged' "$log") == 2 ]]
fi
grep -Fqx 'RX PASS lan=dhcp-e1000e' "$log"
grep -Fqx 'RX PASS wifi=hwsim-associated' "$log"
grep -Fqx 'RX PASS ble=virtual-le-advertisement-received' "$log"
if grep -aE 'WARNING: CPU|BUG:|Oops:|Kernel panic|RX FAIL|Call Trace:|soft lockup' "$log" "$OUT/guest-kernel.log"; then exit 1; fi
