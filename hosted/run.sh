#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# An ephemeral Linux host inside a visible, network-isolated Q35 machine.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
# Parse the launch and its matching teardown together. The operator can
# prepare the next test without changing a running shell's input offsets.
{
: "${ROOT:?}" "${OUT:?}" "${KVER:?}"
[[ $EUID != 0 && ${ACCEL:-} == kvm && -w /dev/kvm ]] || exit 2
case ${1:-} in
    hosted-cpu|hosted-kernel|hosted-kc|tahoe-hosted|hosted-recovery) mode=$1 ;;
    *) exit 2 ;;
esac
work=$(mktemp -d "$OUT/hosted.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
stage=$work/root
ovmf=$ROOT/usr/share/OVMF
limit=100
storage=()
runner=()
machine=q35,accel=kvm
memory=()
display=gtk,zoom-to-fit=on
video=VGA,vgamem_mb=32,edid=on,romfile=
xres=2560
yres=1600
secondary=()
render=()
cmdline='console=ttyS0,115200 oops=panic panic=1 loglevel=7 log_buf_len=4M'
mkdir -p "$work/modules" "$stage"/{bin,sbin,dev,sys,proc,run,tmp}
cp "$(command -v busybox)" "$stage/bin/busybox"
if readelf -l "$stage/bin/busybox" | grep -q INTERP; then exit 2; fi
if [[ $mode == hosted-cpu ]]; then
    bash hosted/modules.sh "$work/modules" fxk
    cp "$work/modules/x86/fxk/fxk.ko" "$stage/"
    install -m755 hosted/cpu-init "$stage/init"
    title='ryxunx | AMD CPU and user mode | FKI'
else
    install -m755 hosted/kernel-init "$stage/init"
    mkdir -p "$stage/lib/firmware/xnu86"
    python3 -m hosted.image "$mode" "$XNU_IMAGE" "$XNU_SHA256" "$stage/lib/firmware/xnu86/kernel.development" "$work/rx_got_generated.h"
    bash hosted/modules.sh "$work/modules" xnu86 "$work/rx_got_generated.h"
    cp "$work/modules/x86/xnu86/xnu86.ko" "$stage/"
    echo "$mode" >"$stage/mode"
    [[ ${RX_VCPUS:-1} =~ ^(1|2|4|8|12|16)$ ]] || exit 2
    echo "${RX_VCPUS:-1}" >"$stage/ncpus"
    title="ryxunx | Linux + XNU | $mode"
fi
cp "$work/modules/fki-ko/fki.ko" "$stage/"
if [[ $mode == tahoe-hosted ]]; then
    [[ ${RX_TRIAL:-} =~ ^trial\.[0-9a-z_]{8}$ && $OUT != *,* ]] || exit 2
    private=$OUT/tahoe-vm/$RX_TRIAL/tahoe-vm
    [[ $(realpath -e "$private") == "$private" && -f $private/vmid && ! -L $private/vmid ]]
    exec 9<"$private/vmid"
    flock -n 9 || { echo 'Another session owns this VM' >&2; exit 1; }
    before=$(stat -c '%d %i %s %y %z' "$private"/{target.raw,vars.fd,vmid})
    python3 -m hosted.system "$OUT/tahoe-vm" "$ovmf/OVMF_VARS_4M.fd" "$stage/boot" --lease 9
    disk=$private/target.raw
elif [[ $mode == hosted-recovery ]]; then
    [[ -z ${RX_TRIAL:-} && $OUT != *,* ]] || exit 2
    python3 -m hosted.recovery "$work"
    disk=$work/BaseSystem.raw
    before=$(stat -c '%d %i %s %y %z' "$disk")
fi
if [[ $mode == tahoe-hosted || $mode == hosted-recovery ]]; then
    seconds=${RX_OBSERVE_SECONDS:-180}
    [[ $seconds =~ ^(180|600|1200)$ ]] || exit 2
    echo "$seconds" >"$stage/seconds"
    python3 "$work/modules/x86/tools/applelogo.py" "$stage/boot/appleLogo.efires" "$stage/boot/logo" --scale 2 >"$work/logo.log"
    iasl -p "$work/battery" vm/battery.asl >"$work/battery.log" 2>&1
    mkdir -m700 "$work/qemu.power"
    python3 vm/battery.py "$work/qemu.power"
    cp vm/battery-enable "$stage/"
    cc -Wall -Wextra -Werror -O2 -static -Ilinux -I"$work/modules/x86/kexts/XnuBattery" \
        hosted/power.c -o "$stage/power"
    bash vm/radio-tools.sh "$stage"
    cp hosted/radios.sh "$stage/"
    # This passphrase belongs only to the software AP in the disposable
    # guest. Do not put it on QEMU's command line or in a log.
    if [[ $mode == hosted-recovery ]]; then
        python3 -c 'import secrets; print(secrets.token_hex(10))' >"$stage/wlan-pass"
        if [[ ${RX_FRAMEWORK_TEST:-0} == 1 ]]; then
            mkdir -p "$stage/opt"
            python3 -m hosted.probe_build "$stage/opt/diagnostics" "$work/modules/gpu/xnu-drm"
        fi
        if [[ ${RX_UART_PROFILE:-0} == 1 ]]; then
            touch "$stage/uart-profile"
        fi
        if [[ -n ${RX_SLEEP_TEST:-} ]]; then
            [[ $RX_SLEEP_TEST =~ ^(s2idle|deep|both)$ ]] || exit 2
            echo "$RX_SLEEP_TEST" >"$stage/sleep-test-mode"
            install -m755 hosted/sleep-test "$stage/"
            cc -Wall -Wextra -Werror -O2 -static hosted/power_button.c -o "$stage/sleep-button"
        fi
    fi
    cc -std=gnu11 -Wall -Wextra -Werror -O2 -static "$work/modules/x86/tools/xnu-wifi.c" -o "$stage/wifi"
    cc -std=gnu11 -Wall -Wextra -Werror -O2 -static -isystem "$ROOT/usr/include" \
        hosted/hci.c -o "$stage/bluetooth"
    cc -std=gnu11 -Wall -Wextra -Werror -O2 -static -isystem "$ROOT/usr/include" \
        vm/ble_peer.c -o "$stage/ble-peer"
    extra=()
    if [[ ${RX_HOSTED_VENUS:-0} == 1 ]]; then
        : "${VK_DRIVER_FILES:?Radeon Vulkan ICD required}"
        machine+=,memory-backend=mem
        memory=(-object memory-backend-memfd,id=mem,size=6144M,share=on)
        display=gtk,gl=on,zoom-to-fit=on
        # KMS owns the panel and mirror. A GL scanout has no CPU surface
        # for QMP to read, so provide Venus on a separate non-VGA device.
        # Retain its GL context even when both KMS heads are active.
        render=(-device virtio-gpu-gl-pci,id=rx-render,hostmem=512M,blob=on,venus=on,romfile=)
        extra+=(virtio_gpu)
        cc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 -static -isystem "$ROOT/usr/include" \
            "$work/modules/gpu/xnu-drm/xnudrmd.c" -o "$stage/xnudrmd"
    fi
    if [[ ${RX_RIGHT_UP:-0} == 1 ]]; then
        xres=1600
        yres=2560
        touch "$stage/right-up"
    fi
    if [[ ${RX_MIRROR:-0} == 1 ]]; then
        touch "$stage/mirror"
        secondary=(-device bochs-display,id=rx-secondary,edid=on,xres=1920,yres=1080,refresh_rate=60000,romfile=)
    fi
    bash hosted/drivers.sh "$stage" nvme bochs xhci_pci usbhid hid_generic evdev ac battery button \
        virtio_pci virtio_input e1000e bridge mac80211_hwsim algif_hash algif_skcipher cmac \
        ecb ccm aes_generic hci_vhci "${extra[@]}"
    ln -s "$ROOT/usr/include/libdrm" "$work/drm"
    cc -Wall -Wextra -Werror -O2 -static -pthread -I"$work" -Ihost -Ihosted \
        "$work/modules/x86/tools/xnu86-screen.c" host/mirror.c -o "$stage/panel" \
        $(pkg-config --cflags --libs --static libdrm)
    cmdline+=" video=Virtual-1:${xres}x${yres}MR@144e net.ifnames=0"
    export TMPDIR=$work
    storage=(-drive "if=none,format=raw,id=target,file=$disk,snapshot=on"
             -serial "file:$work/drivers.log"
             -device nvme,drive=target,serial=ryxunx-target
             -global ICH9-LPC.disable_s3=0 -acpitable "file=$work/battery.aml"
             -object "memory-backend-file,id=rx-telemetry,size=1M,mem-path=$work/qemu.power/battery.bin,share=on"
             -device ivshmem-plain,id=rx-battery,addr=0xd,memdev=rx-telemetry
             -netdev hubport,id=wire0,hubid=8 -device e1000e,netdev=wire0,romfile=
             -netdev hubport,id=wire1,hubid=8 -device e1000e,netdev=wire1,romfile=
             -device qemu-xhci,id=usb -device usb-kbd,bus=usb.0
             -device virtio-multitouch-pci,id=rx-touch -device usb-mouse,bus=usb.0 -S
             -qmp "unix:$work/monitor,server=on,wait=off")
    runner=(python3 -m hosted.overlay "$work" "$disk")
    limit=$((seconds + 95))
    title='ryxunx | Tahoe 26.7.4 | hosted AMD | disposable VM'
    if [[ $mode == hosted-recovery ]]; then
        title='ryxunx | Tahoe Recovery | Linux + XNU | no installed disk'
    fi
fi
(cd "$stage" && find . -print0 | cpio --quiet -o -0 -H newc | gzip -1 > "$work/root.gz")
cp "$ovmf/OVMF_VARS_4M.fd" "$work/vars.fd"
cpu=host
if grep -qw topoext /proc/cpuinfo; then cpu+=,topoext=on; fi
if grep -qw constant_tsc /proc/cpuinfo && grep -qw nonstop_tsc /proc/cpuinfo; then cpu+=,+invtsc; fi
log=$OUT/$mode.log
rc=0
timeout --kill-after=5 "$limit" "${runner[@]}" qemu-system-x86_64 -nodefaults -no-user-config \
  -machine "$machine" "${memory[@]}" -m 6144 -smp sockets=1,cores=12,threads=2 -cpu "$cpu" \
  -smbios type=1,product=ryxunx-hosted-vm -fw_cfg name=opt/ovmf/X-PciMmio64Mb,string=0 \
  -drive "if=pflash,format=raw,readonly=on,file=$ovmf/OVMF_CODE_4M.fd" \
  -drive "if=pflash,format=raw,file=$work/vars.fd" -L "$ROOT/usr/share/qemu" \
  -name "$title" -display "$display" \
  -device "$video,xres=$xres,yres=$yres" "${secondary[@]}" "${render[@]}" \
  -monitor none -serial stdio -no-reboot -nic none "${storage[@]}" \
  -kernel "$ROOT/boot/vmlinuz-$KVER" -initrd "$work/root.gz" \
  -append "$cmdline" \
  >"$work/serial" 2>"$work/observer" || rc=$?
tr -d '\r' <"$work/serial" >"$log"
tr -d '\r' <"$work/observer" >>"$log"
if [[ $mode == tahoe-hosted || $mode == hosted-recovery ]]; then
    if [[ -s "$work/drivers.log" ]]; then
        echo 'RX BEGIN driver services' >>"$log"
        tr -d '\r' <"$work/drivers.log" >>"$log"
    fi
    if [[ $mode == hosted-recovery ]]; then
        [[ $before == "$(stat -c '%d %i %s %y %z' "$disk")" ]] || exit 1
        echo 'RX VERIFIED recovery disk metadata unchanged' >>"$log"
    else
        [[ $before == "$(stat -c '%d %i %s %y %z' "$private"/{target.raw,vars.fd,vmid})" ]] ||
            { echo 'RX FAIL original disk metadata changed'; exit 1; }
        echo 'RX VERIFIED hosted trial metadata unchanged' >>"$log"
    fi
fi
grep -E '^RX |fki: (x86_64|no |Linux uses|kernel symbols|5-level|FRED)|Kernel panic|[Oo]ops:|reboot: Power down' "$log" |cut -c1-150 || :
if ((rc)); then echo "QEMU exit $rc"; exit "$rc"; fi
grep -Fq 'reboot: Power down' "$log"
if [[ $mode == hosted-cpu ]]; then
    grep -Fqx 'RX END hosted-cpu OK' "$log"
else
    python3 -m hosted.image --report "$mode" "$log"
fi
if grep -aqE 'RX FAIL|WARNING: CPU|BUG: |Oops:|Kernel panic|soft lockup|general protection fault' "$log"; then exit 1; fi
exit 0
}
