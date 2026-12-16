#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Bounded visual regression, separate from the Linux/FKI and desktop tests.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}"
: "${CPU_PROFILE:?Select an explicit test CPU profile}"
: "${SECONDS_LIMIT:=383}"
[[ $SECONDS_LIMIT =~ ^[1-9][0-9]+$ ]] && ((SECONDS_LIMIT >= 300)) ||
    { echo 'The regression needs at least 300 s to cover ACPI timeouts.' >&2; exit 2; }
python3 -c 'from PIL import Image,ImageChops'
mkdir -p "$OUT/boot"
result=$(mktemp -d "$OUT/boot/verify.XXXXXX")
export SYSTEM=recovery FIRMWARE=ovmf CPU_PROFILE SECONDS_LIMIT PANEL=gpd60
export RX_POINTER=1 RX_FRAME_DIR=$result VIRTUAL_LAN=1 BLANK_TARGET=1
export VCPUS=${VCPUS:-4}
rc=0
bash boot/run.sh 2>&1 | tee "$result/session.log" || rc=$?
# GNU timeout stops the disposable VM at the observation limit, without
# implying a clean shutdown of macOS. Never count early exits as a full run.
if ((rc != 124)); then
    echo "Unexpected VM exit $rc before the observation limit" >&2
    exit 1
fi
python3 boot/verify.py "$result/session.log" "$result" | tee "$result/screen.log"
echo "Local evidence in $result. Do not publish these files."
