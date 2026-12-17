#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Post-login check for a clean Tahoe user account. No Xcode or Python.
set -euo pipefail
umask 077
export PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
cd "$(dirname "$0")"
[[ $(uname -s) == Darwin && $EUID != 0 ]] || { echo 'Run as a logged-in Mac user.' >&2; exit 2; }
case ${1:-} in
    --ci) [[ ${GITHUB_ACTIONS:-} == true && -d $RUNNER_TEMP ]] || exit 2
          dest=$RUNNER_TEMP ;;
    "") dest=$HOME/ryxunx-diagnostics ;;
    *) exit 2 ;;
esac
version=$(sw_vers -productVersion)
arch=$(uname -m)
[[ $version =~ ^26([.][0-9]+){0,2}$ && $arch == x86_64 ]] ||
    { echo 'Requires an Intel Tahoe login session.' >&2; exit 2; }
mkdir -p "$dest"
folder=$(mktemp -d "$dest/tahoe.XXXXXX")
report=$folder/desktop.txt
record() {
    printf '%s\n' "$1" | tee -a "$report"
    if [[ ${1:-} == RX_TAHOE* && ${GITHUB_ACTIONS:-} == true ]]; then
        printf '::notice title=Tahoe local check::%s\n' "$1"
    fi
}
record "RX_TAHOE system=$version arch=$arch"
ws=0
if pgrep -x WindowServer >/dev/null; then ws=1; fi
record "RX_TAHOE windowserver=$ws"
rc=0
for item in desktop metal; do
    # Never save arbitrary JavaScript output or Apple crash logs.
    line=$(osascript -l JavaScript desktop.js "$item" 2>/dev/null) || line="RX_TAHOE $item failed phase=0"
    if ! [[ $line =~ ^RX_TAHOE\ (desktop|metal)\ [a-z0-9_=\ ]+$ ]]; then
        line="RX_TAHOE $item failed phase=0"
    fi
    record "$line"
    case "$line" in
        'RX_TAHOE desktop displays='*' finder=1 dock=1 windows=3 resizes=9 controls=9') ;;
        'RX_TAHOE metal blits=3 bytes=147456 failed_passes=0') ;;
        'RX_TAHOE metal unavailable') if [[ $rc == 0 ]]; then rc=77; fi ;;
        *) rc=1 ;;
    esac
done
if [[ $ws != 1 ]]; then rc=1; fi
for node in IOPMPowerSource IOUSBHostDevice IONetworkInterface IOBluetoothHCIController; do
    if count=$(ioreg -r -c "$node" -d 1 | awk '/<class /{n++} END {print n+0}'); then
        [[ $count =~ ^[0-9]{1,5}$ ]] && record "RX_TAHOE registry=$node entries=$count"
    fi
done
(
    cd "$folder"
    zip -q -X desktop.zip desktop.txt
    unzip -tq desktop.zip >/dev/null
)
if [[ ${GITHUB_ACTIONS:-} != true ]]; then
    printf 'Local report saved to %s/desktop.zip\n' "$folder"
fi
if [[ $rc != 0 ]]; then
    printf 'Desktop check incomplete (status %s). Review desktop.txt.\n' "$rc" >&2
fi
exit "$rc"
