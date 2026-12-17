#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
mode=check-host
if (( $# )); then mode=check; fi
rc=0
python3 mac/kdk.py "$mode" "$@" || rc=$?
if [[ -t 0 ]]; then read -rp 'Return to close. '; fi
exit "$rc"
