#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# The only supported artifact is a locally compiled open-source test kernel.
set -euo pipefail
umask 077
[[ ${RX_RECIPIENT:-} =~ ^age1[023456789acdefghjklmnpqrstuvwxyz]{58}$ ]] ||
    { echo 'Invalid age X25519 recipient' >&2; exit 2; }
[[ $1 == build/intel/kernel.compile-check && -s $1 && ! -L $1 && ! -e $2 && ! -L $2 ]]
python3 - "$1" <<'PY'
from pathlib import Path
import hashlib, struct, sys
path = Path(sys.argv[1])
if not (path.resolve() == path.absolute() and 0 < path.stat().st_size <= 128 << 20):
    raise SystemExit("Unexpected kernel file")
data = path.read_bytes()
magic, cpu, _, machtype = struct.unpack_from("<4I", data)
if (magic, cpu, machtype) != (0xfeedfacf, 0x1000007, 2):
    raise SystemExit("Expected a linked x86_64 kernel")
print("::notice title=Open XNU test kernel::SHA256=" + hashlib.sha256(data).hexdigest())
PY
age -r "$RX_RECIPIENT" -o "$2" "$1"
test -s "$2"
