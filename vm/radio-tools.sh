#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copy only the utilities and libraries used by the isolated Q35 radios.
set -euo pipefail
stage=${1:?}
shift
[[ -d $stage/bin && ! -L $stage && $stage == "$OUT/"* ]]
mkdir -p "$stage"/{lib64,lib/firmware,opt/iproute2}
cp -L /lib64/ld-linux-x86-64.so.2 "$stage/lib64/"
cp -L "$(command -v ip)" "$stage/opt/iproute2/ip"
for file in regulatory.db regulatory.db.p7s; do
    path="$ROOT/lib/firmware/$file"
    [[ -f $path ]] || path="$path-upstream"
    cp -L "$path" "$stage/lib/firmware/$file"
done
for tool in iw hostapd wpa_supplicant wpa_cli btvirt btmgmt; do
    cp "$(command -v "$tool")" "$stage/bin/$tool"
done
# Resolve only freshly built programs and trusted distribution binaries.
ldd "$@" "$stage/opt/iproute2/ip" "$stage/bin/"{iw,hostapd,wpa_supplicant,wpa_cli,btvirt,btmgmt} |
    awk '$2 == "=>" && $3 ~ /^\// {print $3}' | sort -u > "$stage/libraries"
while read -r path; do cp -L "$path" "$stage/lib/"; done < "$stage/libraries"
rm "$stage/libraries"
