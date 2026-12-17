#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Reuse only David-Birk's GPL x86 switch and layout. The module entry,
# address-space construction and FKI transaction are local. No M1 boot code.
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OUT:=$PWD/build}"
: "${WORLD_SRC:=$OUT/x86-switch}"
mkdir -p "$OUT/modules"
rev=c9e3d281cbdce0f77ea46c1d562e35bbcb3728a6
if [[ ! -e $WORLD_SRC ]]; then
    git init -q "$WORLD_SRC"
    git -C "$WORLD_SRC" fetch --depth=1 https://github.com/David-Birk/xnulinux-x86.git "$rev"
    git -C "$WORLD_SRC" checkout -q --detach "$rev"
fi
for file in m0.h world.S; do
    git -C "$WORLD_SRC" show "$rev:m0/stage1/$file" > "$OUT/modules/$file.upstream"
done
(
    cd "$OUT/modules"
    sha256sum -c - <<'EOF'
b4678fcd136dab0375a2efcf2c38df9261a95d48f6e0e333580575e3b1c52f00  world.S.upstream
0e727a00593b429f4e3fb8f12b3feaaee0adf3573435e310bd32dc7f3686d285  m0.h.upstream
EOF
    cp m0.h.upstream m0.h
    # Replace M0's example body at its exact assembly boundaries. Keep
    # the entry, exception, NMI and return paths together in the same unit.
    sed '/^SYM_FUNC_START_LOCAL(m0_foreign_main)$/,/^SYM_FUNC_END(m0_foreign_main)$/c\
#include "rx_foreign.inc"' world.S.upstream > world.S
    grep -Fqx '#include "rx_foreign.inc"' world.S
)
patch -s -f -p1 -d "$OUT/modules" < linux/world-x86.patch
if grep -Fqx '#define RX_HAS_LOCAL 1' "$OUT/modules/rx_linked.h"; then
    patch -s -f -F 0 -p1 -d "$OUT/modules" < linux/world-gs.patch
fi
cp linux/rx_foreign.inc "$OUT/modules/"
