#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
source sources.env
pin() {
    local url=$1 ref=$2 rev=$3 dst=$4
    if [[ ! -e $dst ]]; then
        git init -q "$dst"
        git -C "$dst" remote add origin "$url"
        git -C "$dst" fetch --depth=1 origin "$ref"
        [[ $(git -C "$dst" rev-parse 'FETCH_HEAD^{commit}') == "$rev" ]]
        git -C "$dst" -c core.autocrlf=false checkout -q --detach "$rev"
    fi
    if [[ $(git -C "$dst" rev-parse HEAD) != "$rev" ]] ||
       [[ -n $(git -C "$dst" status --porcelain --untracked-files=normal) ]]; then
        echo "$dst has local changes or an unexpected revision. Use a fresh directory." >&2
        exit 1
    fi
    printf '%s %s\n' "$dst" "$rev"
}
pin https://github.com/AFK-surf/xnulinux.git "$XNULINUX_COMMIT" "$XNULINUX_COMMIT" upstream
if [[ ${1:-} == --xnu ]]; then
    pin https://github.com/apple-oss-distributions/xnu.git "refs/tags/$XNU_TAG" "$XNU_COMMIT" "${XNU_SRC:-build/xnu}"
fi
