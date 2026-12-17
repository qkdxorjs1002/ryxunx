#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Include only the matching guest modules in the transient boot archive.
set -euo pipefail
stage=${1:?}
shift
mkdir -p "$stage/drivers.d"
for driver in "$@"; do
    modprobe -d "$ROOT" -S "$KVER" --ignore-install --show-depends "$driver"
done | awk '$1 == "insmod" && !seen[$2]++ {print $2}' | while read -r path; do
    base=${path##*/}
    dest="/drivers.d/${base%.ko*}.ko"
    case "$path" in
        *.ko.xz) xz -dc "$path" ;;
        *.ko.zst) zstd -dq -c "$path" ;;
        *.ko.gz) gzip -dc "$path" ;;
        *.ko) cat "$path" ;;
        *) exit 2 ;;
    esac > "$stage$dest"
    echo "$dest"
done >"$stage/drivers"
test -s "$stage/drivers"
