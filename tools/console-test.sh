#!/usr/bin/env bash
# SPDX-License-Identifier: APSL-2.0
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OUT:?}" "${XNU_SRC:?}"
dir=$(mktemp -d "$OUT/console.XXXXXX")
trap 'rm -rf -- "$dir"' EXIT
source_dir=$XNU_SRC/osfmk/console
cp "$source_dir/video_console.c" "$dir/"
patch --batch --fuzz=0 -p1 -d "$dir" <xnu/hosted-console.patch
# Unit-test the actual XNU renderer and clipped writer without privileged
# access or a pretend guest console. The full call is tested in the VM.
python3 - "$dir" <<'PY'
from pathlib import Path
import sys
out=Path(sys.argv[1])
src=(out/"video_console.c").read_text()
part=src[src.index("static void\nvc_render_char("):src.index('#include "ryxunx_console.inc"')]
early=Path("xnu/ryxunx_console.inc").read_text()
part+=early[early.index("static int\nrx_console_blit("):early.index("/*\n * Pre-pmap")]
(out/"blit.inc").write_text(part)
PY
cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$source_dir" -I"$dir" \
    xnu/console_test.c -o "$dir/console"
"$dir/console"
