#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the upstream provider and the diskless x86 PRNG on Linux.
# This does not link a kernel or use live Apple media.
set -euo pipefail
umask 077
ulimit -c 0
cd "$(dirname "$0")/.."
[[ $(uname -s) == Linux && $(uname -m) == x86_64 ]] || {
    echo 'Requires x86_64 Linux' >&2
    exit 2
}
grep -qw rdrand /proc/cpuinfo || { echo 'Requires RDRAND' >&2; exit 2; }
bash tools/fetch.sh
: "${OUT:=$PWD/build}"
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd -P)
W=$(mktemp -d "$OUT/provider.XXXXXX")
export W
echo "Local test directory $W"
export CC=${CC:-cc}
export MBEDTLS=${MBEDTLS:-"$OUT/mbedtls-3.6.8"}
python3 - "$MBEDTLS" <<'PY'
from pathlib import Path
from mac.open_provider import checkout
import sys
checkout(Path(sys.argv[1]))
PY
bash upstream/kexts/free/corecrypto/test/run.sh
cat > "$W/test-config.h" <<'EOF'
#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_MODE_CTR
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_SELF_TEST
#define MBEDTLS_AES_ROM_TABLES
EOF
"$CC" -std=gnu11 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -I"$W" '-DMBEDTLS_CONFIG_FILE="test-config.h"' \
    -Iupstream/xnu-patches/corecrypto/include -I"$MBEDTLS/include" -I"$MBEDTLS/library" \
    xnu/development/prng_test.c \
    "$MBEDTLS"/library/{aes,ctr_drbg,platform_util,constant_time}.c -o "$W/generator"
timeout 60 "$W/generator"
