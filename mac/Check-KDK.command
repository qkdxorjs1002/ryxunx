#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -u
cd "$(dirname "$0")/.."
rc=0
python3 mac/kdk.py check "$@" || rc=$?
if [[ -t 0 ]]; then read -rp 'Return to close. '; fi
exit "$rc"
