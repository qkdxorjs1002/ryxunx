#!/usr/bin/env bash
# SPDX-License-Identifier: APSL-2.0
# This VM tests the Apple kernel independently of the Linux FKI machine layer.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}" "${ROOT:=/}" "${MEDIA:=$PWD/../local-media}"
kc=$MEDIA/BootKernelExtensions.kc
rd=$MEDIA/x86_64SURamDisk.dmg
test -r "$kc" || { echo 'No local Intel KC' >&2; exit 1; }
storage=()
input=()
desktop=${INSTALL_VM:-0}
export INSTALL_VM=$desktop
volatile=${RX_VOLATILE:-0}
[[ $volatile == 0 || ( $volatile == 1 && $desktop == 1 && ${SYSTEM:-} == installed ) ]] ||
    { echo 'Disposable boots require an existing installation' >&2; exit 2; }
if [[ $desktop == 1 ]]; then
    [[ ${SYSTEM:-} =~ ^(recovery|installed|apple)$ && ${FIRMWARE:-ovmf} == ovmf && ${BLANK_TARGET:-0} == 0 ]] ||
        { echo "Installer requires the private OVMF environment" >&2; exit 2; }
    private=$(realpath "$OUT")/tahoe-vm
    if [[ -n ${RX_TRIAL:-} ]]; then
        [[ $RX_TRIAL =~ ^trial\.[0-9a-z_]{8}$ ]] || exit 2
        private=$private/$RX_TRIAL/tahoe-vm
        [[ -f $private/complete && ! -L $private/complete &&
           $(<"$private/complete") == "ryxunx checkpoint v1" ]] ||
            { echo 'Trial is incomplete' >&2; exit 2; }
    fi
    if [[ $SYSTEM != recovery && ! -d $private ]]; then
        echo 'The installer has not prepared a target' >&2
        exit 1
    fi
    vmid=$(python3 boot/private_vm.py "$private" "$ROOT/usr/share/OVMF/OVMF_VARS_4M.fd")
    exec 9<"$private/vmid"
    flock -n 9 || { echo 'Another session owns this disk' >&2; exit 1; }
    if [[ $volatile == 1 ]]; then
        echo 'Disposable VM boot, private disk overlay, temporary firmware variables, offline network.'
    else
        echo 'Private 128 GiB VM target, outbound user network, no host disk or port forwarding.'
    fi
    if [[ $SYSTEM == recovery ]]; then
        echo 'Review the Apple agreement before proceeding in the guest.'
    fi
fi
case ${SYSTEM:=update} in
    update)
        test -r "$rd" || { echo 'No Intel update RAM disk' >&2; exit 1; } ;;
    installed|apple)
        [[ $desktop == 1 ]] || { echo 'MSU requires the private installer disk' >&2; exit 2; } ;;
    recovery)
        test "${FIRMWARE:-ovmf}" = ovmf || { echo 'Recovery requires OVMF' >&2; exit 2; }
        test -f "$MEDIA/BaseSystem.raw" && test -f "$MEDIA/BaseSystem.uuid" ||
            { echo 'Run tools/recovery.py first' >&2; exit 1; }
        disk=$MEDIA/BaseSystem.raw
        write=snapshot=on
        if [[ ${KEEP_RECOVERY_COPY:-0} == 1 ]]; then
            folder=$(mktemp -d "$OUT/boot/recovery.XXXXXX")
            cp --reflink=auto "$disk" "$folder/test.raw"
            disk=$folder/test.raw
            echo "Private recovery test disk in $folder"
            write=cache=writeback
        fi
        storage=(-drive "if=none,id=base,file=$disk,format=raw,$write")
        case ${STORAGE:=nvme} in
            nvme) storage+=(-device nvme,drive=base,serial=ryxunx-vm,bootindex=2) ;;
            ahci) storage+=(-device ide-hd,drive=base,bus=ide.0,bootindex=2) ;;
            *) echo "STORAGE must be nvme or ahci" >&2; exit 2 ;;
        esac ;;
    *) echo "SYSTEM must be update, recovery, apple or installed" >&2; exit 2 ;;
esac
if [[ $SYSTEM != update ]]; then
    input=(-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
           -device usb-tablet,bus=xhci.0)
    if [[ ${VM_CPU_TABLE:-1} == 1 ]]; then
        input+=(-acpitable "file=$OUT/boot/cpu.aml")
    fi
    if [[ $volatile == 1 ]]; then
        input+=(-netdev user,id=lan,restrict=on,ipv6=off -device virtio-net-pci,netdev=lan,romfile=)
    elif [[ $desktop == 1 ]]; then
        input+=(-netdev user,id=lan,ipv6=off -device virtio-net-pci,netdev=lan,romfile=)
    elif [[ ${VIRTUAL_LAN:-0} == 1 ]]; then
        input+=(-netdev user,id=lan,restrict=on -device virtio-net-pci,netdev=lan,romfile=)
    fi
fi
"$OUT/inspect-xnu" "$kc"
if [[ ${RX_QEMU_SMC:-0} == 1 ]]; then
    [[ $SYSTEM == installed && $desktop == 1 && -n ${RX_TRIAL:-} ]] || exit 2
    # Exercise only QEMU's standard ISA and ACPI device in a private trial.
    input+=(-device isa-applesmc)
fi
temp=$(mktemp -d "$OUT/boot/vm.XXXXXX")
trap 'rm -rf -- "$temp"' EXIT
if [[ $desktop == 1 ]]; then
    disk_mode=cache=writeback
    if [[ $volatile == 1 ]]; then
        export TMPDIR=$temp
        disk_mode=snapshot=on
        cp "$private/vars.fd" "$private/vmid" "$temp/"
        before=$(stat -c '%d %i %s %y %z' "$private"/{target.raw,vars.fd,vmid})
    fi
    storage+=(-drive "if=none,format=raw,id=target,file=$private/target.raw,$disk_mode"
              -device nvme,drive=target,serial=ryxunx-target,bootindex=3)
    echo "Private installer QMP in $temp"
elif [[ $SYSTEM == recovery && ${BLANK_TARGET:-0} == 1 ]]; then
    truncate -s 96G "$temp/test-target.raw"
    storage+=(-drive "if=none,format=raw,id=target,file=$temp/test-target.raw"
              -device nvme,drive=target,serial=ryxunx-target,bootindex=3)
fi
case ${PANEL:=gpd60} in
    gpd) display=VGA,vgamem_mb=32,romfile=,edid=on,xres=2560,yres=1600,refresh_rate=144000 ;;
    gpd60) display=VGA,vgamem_mb=32,romfile=,edid=on,xres=2560,yres=1600,refresh_rate=60000 ;;
    default) display=VGA,vgamem_mb=32,romfile= ;;
    *) echo "PANEL must be gpd, gpd60 or default" >&2; exit 2 ;;
esac
case ${VCPUS:=1} in
    1|2|4|6|8|12|24) ;;
    *) echo "Unsupported CPU count" >&2; exit 2 ;;
esac
[[ $SYSTEM != update || $VCPUS == 1 ]] || { echo "The update test is single CPU" >&2; exit 2; }
case ${CPU_PROFILE:=host} in
    host) cpu=host; accel=kvm ;;
    intel) cpu=Skylake-Client; accel=tcg ;;
    # Comparative Intel VM only. Without an explicit vendor, KVM on AMD
    # presents a hybrid CPU (Intel model, AuthenticAMD vendor).
    intel-kvm) cpu=Skylake-Client,vendor=GenuineIntel,vmware-cpuid-freq=on,+invtsc,-hle,-rtm,-pcid; accel=kvm ;;
    *) echo "CPU_PROFILE must be host, intel or intel-kvm" >&2; exit 2 ;;
esac
case ${FIRMWARE:=ovmf} in
    ovmf)
        esp="$temp/boot.fat"
        truncate -s 512M "$esp"
        mkfs.fat -F32 "$esp"
        mmd -i "$esp" ::/EFI ::/EFI/BOOT
        if [[ $SYSTEM == apple || $SYSTEM == installed ]]; then
            selector=msu
            opts=()
            if [[ $SYSTEM == installed ]]; then selector=system; opts+=(--installed); fi
            if [[ $volatile == 1 ]]; then opts+=(--normal-only); fi
            python3 boot/installer.py "$private/target.raw" "$MEDIA" --lease-fd 9 \
                --firmware "$temp" "${opts[@]}" >"$temp/$selector"
            mcopy -i "$esp" "$OUT/boot/DISPATCH.EFI" ::/EFI/BOOT/BOOTX64.EFI
            mcopy -i "$esp" "$temp/apfs.efi" "$temp/reference" "$temp/$selector" ::/
        else
            mcopy -i "$esp" "$OUT/boot/BOOTX64.EFI" ::/EFI/BOOT/
            mcopy -i "$esp" "$kc" ::kernel
        fi
        if [[ $SYSTEM == update ]]; then
            mcopy -i "$esp" "$rd" ::ramdisk
        elif [[ $SYSTEM == recovery ]]; then
            mcopy -i "$esp" "$MEDIA/BaseSystem.uuid" ::volume
        fi
        # Keep the VM identity and variables only for a persistent install.
        state=$temp
        if [[ $desktop == 1 && $volatile == 0 ]]; then
            state=$private
        elif [[ $desktop != 1 ]]; then
            vmid=$(python3 -c 'import sys, uuid; u=uuid.uuid4(); open(sys.argv[1], "wb").write(u.bytes_le); print(u)' "$temp/vmid")
            cp "$ROOT/usr/share/OVMF/OVMF_VARS_4M.fd" "$state/vars.fd"
        fi
        mcopy -i "$esp" "$state/vmid" ::vmid
        firmware=(-drive "if=pflash,format=raw,readonly=on,file=$ROOT/usr/share/OVMF/OVMF_CODE_4M.fd"
                  -drive "if=pflash,format=raw,file=$state/vars.fd"
                  -drive "if=none,format=raw,file=$esp,id=esp,readonly=on"
                  -device virtio-blk-pci,drive=esp,romfile=,bootindex=1
                  -device "$display" -uuid "$vmid"
                  -global ICH9-LPC.disable_s3=1)
        ;;
    bios)
        firmware=(-bios "$ROOT/usr/share/seabios/bios-256k.bin"
                  -device "VGA,romfile=$ROOT/usr/share/seabios/vgabios-stdvga.bin"
                  -kernel "$OUT/boot/ryxunx.elf" -initrd "$kc,$rd")
        ;;
    *) echo "FIRMWARE must be ovmf or bios" >&2; exit 2 ;;
esac
label=$SYSTEM
smp=$VCPUS
if [[ $volatile == 1 ]]; then
    label=sample
    if [[ $CPU_PROFILE == host && $VCPUS == 24 ]]; then
        smp=sockets=1,cores=12,threads=2
        if grep -qw topoext /proc/cpuinfo; then cpu+=,topoext=on; fi
        if grep -qw constant_tsc /proc/cpuinfo && grep -qw nonstop_tsc /proc/cpuinfo; then
            cpu+=,+invtsc
        fi
    fi
fi
log=$(mktemp "$OUT/boot/$CPU_PROFILE-$FIRMWARE-$label-${STORAGE:-ram}-$PANEL.XXXXXX.log")
echo "Private serial log $log"
# Only VM-owned media. Recovery tests use restricted SLIRP. Interactive
# installation needs DHCP and outbound access to Apple's installer servers.
memory=6144
if [[ $desktop == 1 ]]; then
    memory=8192
    SECONDS_LIMIT=0
    if [[ $volatile == 1 ]]; then SECONDS_LIMIT=240; fi
    unset RX_POINTER RX_FRAME_DIR
fi
rc=0
timeout -k 5 "${SECONDS_LIMIT:-30}" qemu-system-x86_64 -nodefaults -no-user-config \
    -machine "q35,accel=$accel" -m "$memory" -smp "$smp" -cpu "$cpu" -no-reboot \
    -name "ryxunx | Intel Tahoe $label | $CPU_PROFILE | $FIRMWARE" -display gtk,zoom-to-fit=on \
    -L "$ROOT/usr/share/qemu" "${firmware[@]}" "${storage[@]}" "${input[@]}" \
    -serial stdio -monitor none -qmp "unix:$temp/monitor,server=on,wait=off" \
    2>&1 | python3 boot/observe.py "$temp" "$kc" | tee "$log" || rc=$?
echo "QEMU exit $rc"
if [[ $volatile == 1 ]]; then
    [[ $before == "$(stat -c '%d %i %s %y %z' "$private"/{target.raw,vars.fd,vmid})" ]] ||
        { echo 'Persistent VM metadata changed' >&2; exit 1; }
    echo 'RX PASS disposable sample preserved disk and firmware metadata' |tee -a "$log"
    if [[ $rc == 124 ]] && grep -aFq 'HANDOFF TO XNU' "$log" && ! grep -aFq 'Darwin Kernel Version' "$log"; then
        echo 'RX HALT disposable handoff without Darwin banner' |tee -a "$log"
    fi
fi
if grep -aqE 'macOS Update Ass.*Child process exited [1-9]|Child process exited 11|OS_REASON_CODESIGNING .*Launch Constraint Violation|RX original stopped|Operation: Install Mobile Software Update failed' "$log"; then
    echo "Installer or EFI failed. Keep the original disk and inspect the private log." >&2
    exit 1
fi
if grep -aqiE 'panic\(|panic:|kernel panic' "$log"; then echo 'XNU panic' >&2; exit 1; fi
if grep -aq 'Waiting for DSMOS' "$log" && ! grep -aq 'DSMOS has arrived' "$log"; then
    echo 'No DSMOS registration recorded. Desktop boot unverified.' >&2
    exit 3
fi
grep -aq 'Darwin Kernel Version' "$log" || { echo 'No Darwin boot banner' >&2; exit 1; }
if grep -aq 'hello, launchd' "$log"; then
    echo 'Apple launchd started in the standalone kernel VM.'
    if grep -aq 'Successfully spawned WindowServer\[' "$log"; then
        echo 'WindowServer spawned. Check the actual display and input separately.'
    fi
else
    echo 'No launchd startup observed' >&2
    exit 1
fi
if [[ $rc != 0 ]]; then exit "$rc"; fi
