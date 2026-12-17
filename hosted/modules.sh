#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# A separate build of the x86 hosted ABI. Never load these on the build host.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${RX_LAB:?}" "${KDIR:?}" "${KVER:?}" "${1:?private empty build directory}"
[[ $EUID != 0 && $KVER == 6.12.* && -s $KDIR/Module.symvers ]]
tree=$RX_LAB/intel-xnu-ref
pin=b2245ce0ce368e4dff0bb647c91011202e8a130a
dest=$(realpath -e "$1")
[[ -d $dest && -O $dest && -z $(ls -A "$dest") ]]
if [[ ! -d $tree ]]; then
    git init -q "$tree"
    git -C "$tree" -c core.hooksPath=/dev/null fetch --no-tags --depth=1 \
        https://github.com/Dippy1234/xnulinux-intel.git "$pin"
fi
[[ ! -L $tree && -d $tree/.git ]]
export GIT_NO_REPLACE_OBJECTS=1
[[ $(git -C "$tree" rev-parse --verify "$pin^{commit}") == "$pin" ]]
# Work from the pinned tree, irrespective of any checkout edits.
git -C "$tree" archive "$pin" fki-ko x86/include x86/fxk x86/xnu86 x86/tools/xnu86-screen.c \
    x86/tools/applelogo.py x86/kexts/XnuBattery/battery_proto.h \
    x86/tools/xnu-wifi.c x86/tools/xnu-wifi-join.h x86/kexts/XnuWiFi/link.h \
    gpu/xnu-drm/xnudrmd.c gpu/xnu-drm/xnudrmd.h gpu/xnu-drm/xnudrm_proto.h | tar -xf - -C "$dest"
patch -s -f -p1 -F 0 -d "$dest" < hosted/linux-6.12.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/fxk-stack.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/local-only.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/apfs-root.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/panel-timing.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/direct-touch.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/panel-outputs.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/display-resume.patch
patch -s -f -p1 -F 0 -d "$dest" < hosted/virtio-only.patch
case ${2:-} in
    fxk) ;;
    xnu86|check-patches)
        patch -s -f -p1 -F 0 -d "$dest/x86/include" < xnu/resume-abi.patch
        patch -s -f -p1 -F 0 -d "$dest" < hosted/kernel-got.patch
        patch -s -f -p1 -F 0 -d "$dest" < hosted/suspend.patch
        if [[ $2 == check-patches ]]; then
            echo 'RX PASS pinned x86 Linux patch sequence with zero fuzz'
            exit 0
        fi
        cp hosted/rx_got.h hosted/rx_suspend.h "${3:?missing ABI header}" "$dest/x86/xnu86/"
        ;;
    *) exit 2 ;;
esac
for part in fki-ko "x86/$2"; do
    args=()
    if [[ $part != fki-ko ]]; then args+=(KBUILD_EXTRA_SYMBOLS="$dest/fki-ko/Module.symvers"); fi
    make -s -j"${JOBS:-8}" -C "$KDIR" M="$dest/$part" "${args[@]}" modules
    [[ $(modinfo -F vermagic "$dest/$part/"*.ko) == "$KVER "* ]]
done
echo "RX BUILT pinned Linux FKI, fxk and xnu86 for $KVER"
