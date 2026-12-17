#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Start only with the requested hardware present. CPU rendering must never
# be reported as a hardware-accelerated macOS session.
set -euo pipefail
cd "$(dirname "$0")/.."
dir=${OUT:-$PWD/build}/venus
[[ -c /dev/xnu-hostcall ]] || { echo 'No FKI service device' >&2; exit 1; }
shopt -s nullglob
for render in /sys/class/drm/renderD*; do
    dev=$render/device
    [[ -r $dev/vendor && -r $dev/device ]] || continue
    [[ $(<"$dev/vendor") == 0x1002 && $(<"$dev/device") == 0x150e ]] || continue
    [[ $(basename "$(readlink -f "$dev/driver")") == amdgpu ]] || continue
    node="/dev/dri/${render##*/}"
    [[ -c $node && -r $node && -w $node ]] || continue
    [[ -x $dir/bridge-src/xnudrmd && -x $dir/install/libexec/virgl_render_server ]] || exit 1
    icds=(/usr/share/vulkan/icd.d/radeon_icd*.json)
    for icd in "${icds[@]}"; do
        [[ $icd != *i686* ]] || continue
        export VK_DRIVER_FILES=$icd
        export LD_LIBRARY_PATH="$dir/install/lib"
        # RADV only. Reject multi-GPU selection of a different PCI device.
        pci=$(basename "$(readlink -f "$dev")")
        pci=${pci//[:.]/_}
        export DRI_PRIME="pci-${pci}!"
        summary=$(vulkaninfo --summary)
        grep -Eq 'deviceID[[:space:]]*=[[:space:]]*0x150e' <<< "$summary" || exit 1
        grep -Eq 'driverName[[:space:]]*=[[:space:]]*radv' <<< "$summary" || exit 1
        exec "$dir/bridge-src/xnudrmd" --virgl "$node"
    done
done
echo 'No usable Radeon 890M RADV device' >&2
exit 1
