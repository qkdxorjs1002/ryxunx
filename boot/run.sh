#!/usr/bin/env bash
# SPDX-License-Identifier: APSL-2.0
# This VM tests the Apple kernel independently of the Linux FKI machine layer.
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}" "${ROOT:=/}" "${MEDIA:=$PWD/../local-media}"
kc=$MEDIA/BootKernelExtensions.kc
rd=$MEDIA/x86_64SURamDisk.dmg
test -r "$rd" && test -r "$kc" || { echo 'No local Intel update assets' >&2; exit 1; }
"$OUT/inspect-xnu" "$kc"
temp=$(mktemp -d "$OUT/boot/vm.XXXXXX")
trap 'rm -rf -- "$temp"' EXIT
case ${CPU_PROFILE:=host} in
    host) cpu=host; accel=kvm ;;
    intel) cpu=Skylake-Client; accel=tcg ;;
    # Comparative Intel VM only. Without an explicit vendor, KVM on AMD
    # presents a hybrid CPU (Intel model, AuthenticAMD vendor).
    intel-kvm) cpu=Skylake-Client,vendor=GenuineIntel,vmware-cpuid-freq=on,+invtsc,-hle,-rtm,-pcid; accel=kvm ;;
    *) echo "CPU_PROFILE must be host, intel or intel-kvm" >&2; exit 2 ;;
esac
log="$OUT/boot/$CPU_PROFILE.log"
# No host storage or network. The modules are private RAM copies.
rc=0
timeout -k 5 "${SECONDS_LIMIT:-30}" qemu-system-x86_64 -nodefaults -no-user-config \
    -machine "q35,accel=$accel" -m 3072 -smp 1 -cpu "$cpu" -no-reboot \
    -name "ryxunx | Intel Tahoe KC | $accel" -display gtk,zoom-to-fit=on \
    -L "$ROOT/usr/share/qemu" -bios "$ROOT/usr/share/seabios/bios-256k.bin" \
    -device "VGA,romfile=$ROOT/usr/share/seabios/vgabios-stdvga.bin" \
    -serial stdio -monitor none -qmp "unix:$temp/monitor,server=on,wait=off" \
    -kernel "$OUT/boot/ryxunx.elf" -initrd "$kc,$rd" \
    2>&1 | python3 boot/observe.py "$temp" "$kc" | tee "$log" || rc=$?
echo "QEMU exit $rc"
if grep -qiE 'panic\(|panic:|kernel panic' "$log"; then echo 'XNU panic' >&2; exit 1; fi
grep -q 'Darwin Kernel Version' "$log" || { echo 'No Darwin boot banner' >&2; exit 1; }
echo 'Darwin banner observed. User space and the Linux integration require independent verification.'
if [[ $rc != 0 ]]; then exit "$rc"; fi
