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
export XNU_SRC=${XNU_SRC:-$OUT/xnu}
export RX_IDLE=${RX_IDLE:-1}
[[ $RX_IDLE == 0 || $RX_IDLE == 1 ]] || exit 2
export RX_MIRROR=${RX_MIRROR:-0}
[[ $RX_MIRROR == 0 || $RX_MIRROR == 1 ]] || exit 2
secondary=()
if [[ $RX_MIRROR == 1 ]]; then
    secondary=(-device bochs-display,id=rx-secondary,edid=on,xres=1920,yres=1080,refresh_rate=60000,romfile=)
fi
case ${VIDEO:=bochs} in
    bochs) video=VGA,vgamem_mb=32,edid=on,romfile= ;;
    virtio) video=virtio-gpu-pci ;;
    *) echo 'VIDEO must be bochs or virtio' >&2; exit 1 ;;
esac
case $ACCEL in
  kvm) cpu=host
       [[ -w /dev/kvm ]] || { echo 'Need /dev/kvm access or explicitly set ACCEL=tcg' >&2; exit 1; }
       if grep -qw topoext /proc/cpuinfo; then cpu=host,topoext=on; fi
       # The test is local and never live-migrated. Advertise invariant
       # TSC only when Linux reports both host capabilities.
       if grep -qw constant_tsc /proc/cpuinfo && grep -qw nonstop_tsc /proc/cpuinfo; then
           cpu+=,+invtsc
       fi ;;
  tcg) cpu=max ;;
  *) echo 'ACCEL must be kvm or tcg' >&2; exit 1 ;;
esac
test -r "$KERNEL" && test -s "$OUT/initramfs.gz" || { echo "Missing kernel or initramfs" >&2; exit 1; }
tmp=$(mktemp -d "$OUT/qemu.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
python3 vm/testdisk.py "$tmp/disk.raw"
python3 vm/battery.py "$tmp"
cp "$OVMF/OVMF_VARS_4M.fd" "$tmp/vars.fd"
log=$tmp/test.log
kernel_log=$tmp/kernel.log
launcher=()
vm_title='ryxunx | x86_64 | GPD validation'
machine="q35,accel=$ACCEL"
memory=()
display=gtk,zoom-to-fit=on
observer=(python3 vm/observe.py "$tmp")
if [[ ${RX_VENUS:-0} == 1 ]]; then
    [[ $ACCEL == kvm && ${RX_LINKED:-0} == 1 && $RX_MIRROR == 0 && ${RX_M2V:-0} == 0 ]] || exit 2
    machine+=,memory-backend=mem
    memory=(-object "memory-backend-memfd,id=mem,size=${RAM}M,share=on")
    display=gtk,gl=on,zoom-to-fit=on
    video=virtio-vga-gl,hostmem=512M,blob=on,venus=on,romfile=
    vm_title='ryxunx | Darwin FKI + Venus | Radeon 890M'
    # The Venus test renders off-screen and has its own pixel verifier.
    observer=(cat)
fi
if [[ ${RX_M2V:-0} == 1 ]]; then
    : "${M2V:?Missing local Metal bridge}"
    launcher=(python3 vm/gpu/stream.py)
fi
rc=0
# QEMU's Q35 DSDT revision 1 limits AML arithmetic to 32 bits, including
# SSDTs. Keep this virtual machine's PCI registers inside that aperture.
timeout --kill-after=5 360 "${launcher[@]}" qemu-system-x86_64 -nodefaults -no-user-config \
    -machine "$machine" "${memory[@]}" -cpu "$cpu" -smp "sockets=1,cores=$CORES,threads=$THREADS" -m "$RAM" \
    -smbios type=1,product=ryxunx-fki-test \
    -global ICH9-LPC.disable_s3=0 -acpitable "file=$OUT/battery.aml" \
    -fw_cfg name=opt/ovmf/X-PciMmio64Mb,string=0 \
    -object "memory-backend-file,id=rx-telemetry,size=1M,mem-path=$tmp/battery.bin,share=on" \
    -device ivshmem-plain,id=rx-battery,addr=0xd,memdev=rx-telemetry \
    -drive "if=pflash,format=raw,readonly=on,file=$OVMF/OVMF_CODE_4M.fd" \
    -drive "if=pflash,format=raw,file=$tmp/vars.fd" \
    -L "$ROOT/usr/share/qemu" -name "$vm_title" \
    -display "$display" -serial "file:$kernel_log" -serial stdio -monitor none -no-reboot \
    -qmp "unix:$tmp/monitor,server=on,wait=off" \
    -device "$video,xres=2560,yres=1600" "${secondary[@]}" -device qemu-xhci,id=usb \
    -device usb-kbd,bus=usb.0 -device usb-tablet,bus=usb.0 \
    -drive "if=none,format=raw,id=nv,file=$tmp/disk.raw,readonly=on" -device nvme,drive=nv,serial=RYXUNX-TEST \
    -netdev user,id=lan,restrict=on -device e1000e,netdev=lan,romfile= \
    -netdev hubport,id=wire0,hubid=8 -device e1000e,netdev=wire0,romfile= \
    -netdev hubport,id=wire1,hubid=8 -device e1000e,netdev=wire1,romfile= \
    -kernel "$KERNEL" -initrd "$OUT/initramfs.gz" \
    -append "console=tty0 console=ttyS0,115200 video=Virtual-1:${physical}MR@144e rx_idle=$RX_IDLE rx_mirror=$RX_MIRROR net.ifnames=0 oops=panic panic=1 loglevel=7" \
    2>&1 | "${observer[@]}" | stdbuf -oL tr -d '\r' | tee "$log" || rc=$?
[[ -f $kernel_log ]] || { echo 'Missing kernel console' >&2; exit 1; }
tr -d '\r' < "$kernel_log" >"$tmp/kernel.clean"
if [[ ${RX_VENUS:-0} == 1 ]]; then
    mv "$tmp/kernel.clean" "$OUT/venus-fki-kernel.log"
    mv "$log" "$OUT/venus-fki.log"
    log=$OUT/venus-fki.log
    if ((rc)); then tail -20 "$OUT/venus-fki-kernel.log" >&2; exit "$rc"; fi
    grep -Fq 'reboot: Power down' "$OUT/venus-fki-kernel.log"
    [[ $(grep -Fxc 'RX PASS Darwin DRM reports absent service' "$log") == 2 ]]
    [[ $(grep -Fxc 'RX PASS Darwin DRM Venus calls=11 parameters=7 capset=4 bytes=160 context=matched' "$log") == 3 ]]
    [[ $(grep -c '^RX PASS Darwin Venus submission calls=[1-9][0-9]* bytes=[1-9][0-9]* raster=4194304 control=4194303$' "$log") == 3 ]]
    runs=3
    if [[ -n ${RX_METALLIB:-} ]]; then
        runs=6
        grep -Fqx 'RX PASS translated Metal shader digests' "$log"
        [[ $(grep -c '^RX PASS Darwin Venus MSL calls=[1-9][0-9]* bytes=[1-9][0-9]* words=4096000 bgra=4096000 control=4095999$' "$log") == 3 ]]
    fi
    [[ $(grep -c '^device: .*Venus.*Radeon.*890M' "$log") == "$runs" ]]
    if grep -Fqx '#define RX_HAS_THREADS 1' "$OUT/modules/rx_linked.h"; then
        [[ $(grep -c '^RX PASS Darwin threads phase=venus ' "$log") == "$runs" ]]
    fi
    [[ $(grep -c '^raster .*matching=4194304 negative_control=4194303' "$log") == 3 ]]
    grep -Fqx 'RX END Darwin Venus OK' "$log"
    if grep -aE 'WARNING: CPU|BUG:|Oops:|Kernel panic|RX FAIL|Call Trace:|soft lockup' "$log" "$OUT/venus-fki-kernel.log"; then exit 1; fi
    echo 'RX PASS Darwin DRM service and FKI Venus raster x3'
    exit 0
fi
mv "$tmp/kernel.clean" "$OUT/guest-kernel.log"
mv "$log" "$OUT/guest.log"
log=$OUT/guest.log
if ((rc)); then tail -30 "$OUT/guest-kernel.log" >&2; exit "$rc"; fi
grep -Fq 'reboot: Power down' "$OUT/guest-kernel.log"
grep -Fqx 'RX PASS scanout=2560x1600 pixels=6' "$log"
if [[ -n ${RX_METALLIB:-} ]]; then
    grep -Fqx 'RX PASS private metallib matched host digest' "$log"
fi
if [[ $RX_MIRROR == 1 ]]; then
    [[ $(grep -c '^RX PASS mirror=1920x1080 fit=1728x1080 border=96$' "$log") == $((2+RX_IDLE)) ]]
fi
grep -Fqx 'RX PASS usb-input=tablet+keyboard' "$log"
grep -Fqx 'RX PASS touch=direct-press-release' "$log"
[[ $(grep -c '^RX PASS xnu0 ARP' "$log") == 2 ]]
grep -Fqx 'RX END OK' "$log"
[[ $(grep -c '^RX PASS fki ' "$log") == 2 ]]
grep -Fqx 'RX PASS reload' "$log"
grep -Fqx 'RX PASS rejected-corrupt-platform' "$log"
awk '/^RX PASS FKI separate-space / {
    if (NF != 6 || $5 !~ /^pages=[1-9][0-9]*$/ || $6 !~ /^switches=[1-9][0-9]*$/ ||
        2 * substr($5,7) != 0 + substr($6,10)) bad = 1
    records++
} END { exit (bad || records != 2) }' "$log"
[[ $(grep -c '^RX PASS XNU SecureDT cpus=' "$log") == 2 ]]
[[ $(grep -c '^RX PASS FKI platform clock' "$log") == 2 ]]
[[ $(grep -c '^RX PASS FKI disk GPT=primary+backup ' "$log") == $((3+RX_IDLE)) ]]
[[ $(grep -c '^RX PASS diagnostics zip=2 mode=0600' "$log") == 2 ]]
grep -Fqx 'RX PASS guest-s3-resume' "$log"
grep -Fqx "RX PASS Q35 MADT enabled=$((CORES*THREADS)) ioapics=1" "$log"
if [[ ${RX_DRIVERS:-0} == 1 ]]; then
    [[ $(grep -c '^RX PASS GPD modules=' "$log") == $((2+RX_IDLE)) ]]
    grep -Eq '^RX PASS GPD modules=19 firmware=[1-9][0-9]* phase=boot$' "$log"
    grep -Eq '^RX PASS GPD modules=19 firmware=[1-9][0-9]* phase=S3$' "$log"
    if [[ $RX_IDLE == 1 ]]; then
        grep -Eq '^RX PASS GPD modules=19 firmware=[1-9][0-9]* phase=s2idle$' "$log"
    fi
fi
grep -Fqx 'RX PASS live charger=1' "$log"
grep -Fqx 'RX PASS live charger=0' "$log"
if grep -Fqx '#define RX_HAS_BATTERY 1' "$OUT/modules/rx_linked.h"; then
    [[ $(grep -c '^RX PASS Darwin battery ' "$log") == $((5+RX_IDLE)) ]]
fi
grep -Fqx 'RX PASS FKI battery=75% ac=0 charging=0 uv=11400000' "$log"
if [[ $RX_IDLE == 1 ]]; then
    grep -Fqx 'RX PASS FKI battery=76% ac=1 charging=1 uv=11850000' "$log"
    grep -q '^RX PASS guest-s2idle-resume elapsed=' "$log"
    grep -Fqx 'RX CHECK sent guest ACPI power button' "$log"
    grep -Fq 'PM: suspend entry (s2idle)' "$OUT/guest-kernel.log"
    grep -Fq 'PM: suspend entry (deep)' "$OUT/guest-kernel.log"
    grep -Fqx 'RX PASS retained PE session, SecureDT, power and NVMe-GPT after s2idle' "$log"
    [[ $(grep -c '^RX PASS post-resume display+input' "$log") == 2 ]]
    [[ $(grep -c '^RX USB .* port-ids=' "$log") == 2 ]]
fi
grep -Fqx 'RX PASS post-resume display+input' "$log"
if [[ ${RX_M2V:-0} == 1 ]]; then
    grep -Fqx 'RX PASS libxnu_m2v AIR Radeon 890M 3x1048576' "$log"
    [[ $(grep -c '^RX bridge AIR round=[123] words=1048576 wrong=0$' "$log") == 3 ]]
    grep -Fqx 'RX PASS libxnu_m2v BGRA8 Radeon 890M 3x4096000' "$log"
    for pass in 1 2 3; do
        grep -Fqx "RX bridge raster pass=$pass pixels=4096000 wrong=0" "$log"
    done
    grep -Fqx 'RX PASS Radeon scanout=2560x1600 BGRA8' "$log"
    if [[ $RX_MIRROR == 1 ]]; then
        grep -Fqx 'RX PASS Radeon mirror=1920x1080 BGRA8' "$log"
    fi
fi
if [[ -n ${XNU_IMAGE:-} ]]; then
    [[ $(grep -c '^RX PASS Intel Mach-O staged' "$log") == 2 ]]
fi
if [[ ${RX_LINKED:-0} == 1 ]]; then
    rotate=0
    [[ $PANEL != portrait ]] || rotate=1
    grep -Fqx 'RX PASS linked PE refuses missing XNU' "$log"
    if grep -Fqx '#define RX_HAS_MEMORY 1' "$OUT/modules/rx_linked.h"; then
        [[ $(grep -c '^RX PASS Darwin RAM .* wake=0$' "$log") == 2 ]]
        [[ $(grep -c '^RX PASS Darwin RAM ' "$log") == $((3+RX_IDLE)) ]]
        grep -q "^RX PASS Darwin RAM .* wake=$((1+RX_IDLE))$" "$log"
    fi
    if grep -Fqx '#define RX_HAS_LOCAL 1' "$OUT/modules/rx_linked.h"; then
        if (( CORES * THREADS > 1 )); then
            [[ $(grep -Fxc 'RX PASS FKI NMI private-GS Linux-GS private-GS' "$log") == 2 ]]
        fi
        [[ $(grep -c '^RX PASS Darwin GS .* wake=0$' "$log") == 2 ]]
        [[ $(grep -c '^RX PASS Darwin GS ' "$log") == $((3+RX_IDLE)) ]]
        grep -q "^RX PASS Darwin GS .* wake=$((1+RX_IDLE))$" "$log"
    fi
    [[ $(grep -c "^RX PASS linked Darwin=25 .* portrait=$rotate$" "$log") == 2 ]]
    if grep -Fqx '#define RX_HAS_MACHINE 1' "$OUT/modules/rx_linked.h"; then
        [[ $(grep -c '^RX PASS Darwin machine .* wake=0$' "$log") == 2 ]]
        [[ $(grep -c '^RX PASS Darwin machine ' "$log") == $((3+RX_IDLE)) ]]
        grep -q "^RX PASS Darwin machine .* wake=$((1+RX_IDLE))$" "$log"
    fi
    if grep -Fqx '#define RX_HAS_THREADS 1' "$OUT/modules/rx_linked.h"; then
        [[ $(grep -c '^RX PASS Darwin threads phase=boot ' "$log") == 2 ]]
        [[ $(grep -c '^RX PASS Darwin threads phase=resume' "$log") == $((1+RX_IDLE)) ]]
        grep -q '^RX PASS Darwin threads phase=network ' "$log"
    fi
    if grep -Fqx '#define RX_HAS_IO 1' "$OUT/modules/rx_linked.h"; then
        for medium in WPA2 e1000e; do
            grep -q "^RX PASS Darwin network $medium tx=[0-9]* rx=[0-9]* loss=0$" "$log"
        done
        [[ $(grep -c '^RX PASS Darwin I/O disk=size+read+sync ' "$log") == $((3+RX_IDLE)) ]]
        for ((epoch=0; epoch<2+RX_IDLE; ++epoch)); do
            grep -Fqx "RX PASS Darwin I/O tablet+keyboard xnu0-ARP wake=$epoch" "$log"
        done
    fi
    if grep -Fqx '#define RX_HAS_CHANNEL 1' "$OUT/modules/rx_linked.h"; then
        grep -Fqx 'RX PASS Darwin XnuChan malformed packet, exclusive open and early disconnect' "$log"
        grep -Fqx 'RX PASS Darwin XnuChan BLE GATT reads=6 events=14 fragments=2 disconnects=2' "$log"
    fi
    if grep -Fqx '#define RX_HAS_CONSOLE 1' "$OUT/modules/rx_linked.h"; then
        [[ $(grep -c '^RX PASS XNU console glyphs' "$log") == $((2+RX_IDLE)) ]]
        if [[ $RX_MIRROR == 1 ]]; then
            [[ $(grep -c '^RX PASS XNU mirror glyphs' "$log") == $((2+RX_IDLE)) ]]
        fi
    fi
else
    [[ $(grep -c '^RX PASS data-only image NX' "$log") == 2 ]]
fi
grep -Fqx 'RX PASS lan=dhcp-e1000e' "$log"
grep -Fqx 'RX PASS lan=virtual-gateway-arp' "$log"
grep -Fqx 'RX PASS wifi=hwsim-associated' "$log"
grep -Fqx 'RX PASS wifi=virtual-wpa2-ccmp namespaces=2 packets=6 loss=0' "$log"
grep -Fqx 'RX PASS FKI to WPA2 station via xnu0 packets=6 loss=0' "$log"
grep -Fqx 'RX PASS FKI to virtual e1000e cable via xnu0 packets=6 loss=0' "$log"
grep -Fqx 'RX PASS ble=virtual-le-advertisement-received' "$log"
grep -Fqx 'RX PASS ble=vhci-gatt battery-service=75% reads=3' "$log"
grep -Fqx 'RX PASS retained PE session, SecureDT, power and NVMe-GPT after S3' "$log"
if grep -aE 'WARNING: CPU|BUG:|Oops:|Kernel panic|RX FAIL|Call Trace:|soft lockup' "$log" "$OUT/guest-kernel.log"; then exit 1; fi
