#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build just the platform's early DT reader, under its original APSL.
set -euo pipefail
cd "$(dirname "$0")/.."
export OUT=${OUT:-$PWD/build}
export XNU_SRC=${XNU_SRC:-$OUT/xnu}
bash tools/fetch.sh --xnu
pe=$OUT/pe
mkdir -p "$pe" "$OUT/modules"
python3 tools/linked.py "$pe/rx_linked.h"
cp "$pe/rx_linked.h" "$OUT/modules/"
# Use the original structs, parser and bounds checks. Replace the kernel's
# include preamble only, with our freestanding, heapless boot environment.
python3 - "$XNU_SRC" "$pe" <<'PY'
from pathlib import Path
import sys
src,dst=map(Path,sys.argv[1:])
video=(src/"pexpert/pexpert/pexpert.h").read_text()
first=video.index("struct PE_Video {")
(dst/"rx_video.h").write_text(video[first:video.index("};", first)+2]+";\n")
for name,subdir,begin,end,extra in [
    ("device_tree.h","pexpert","#include <stdbool.h>","#include <sys/appleapiopts.h>",""),
    ("device_tree.c","gen","#include <pexpert/protos.h>","#include <sys/types.h>",'#include "device_tree.h"')]:
    data=(src/"pexpert"/subdir/name).read_text()
    assert data.count(begin)==data.count(end)==1
    data=data[:data.index(begin)]+'#include "abi.h"\n'+extra+data[data.index(end)+len(end):]
    (dst/name).write_text(data)
PY
flags=(-std=gnu11 -O2 -m64 -mno-red-zone -mgeneral-regs-only -fpie -ffreestanding
       -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables
       -ffunction-sections -fdata-sections -fcf-protection=branch -Wall -Werror
       -I"$pe" -Ixnu/pe -Ilinux -I"$XNU_SRC/pexpert" -Iupstream/xnu-patches/include
       -Iupstream/gpu/xnu-drm)
cc "${flags[@]}" -c "$pe/device_tree.c" -o "$pe/device_tree.o"
cc "${flags[@]}" -c xnu/pe/start.c -o "$pe/start.o"
cc "${flags[@]}" -fstack-usage -c xnu/pe/io.c -o "$pe/io.o"
# Never link an empty C function. GCC can fold a specialized indirect
# callback into an unreachable block with a symbol but no instructions.
# Check the objects before the linker discards these empty sections.
nm -S --defined-only "$pe/"{start,io,device_tree}.o |
    awk 'NF >= 2 && $(NF-1) ~ /^[tT]$/ && (NF != 4 || $2 ~ /^0+$/) {
        print "Empty platform function: " $NF > "/dev/stderr"; bad=1
    } END { exit (bad != 0) }'
cc -m64 -c xnu/pe/cooperate.S -o "$pe/cooperate.o"
ld -m elf_x86_64 --gc-sections --no-undefined -T xnu/pe/layout.ld \
   "$pe/start.o" "$pe/device_tree.o" "$pe/io.o" "$pe/cooperate.o" -o "$pe/platform.elf"
nm "$pe/platform.elf" | grep -E ' (rx_platform_start|SecureDTInit|SecureDTLookupEntry|SecureDTGetProperty)$'
if grep -qx '#define RX_HAS_IO 1' "$pe/rx_linked.h"; then
    nm "$pe/platform.elf" | grep -qx 'ffffff8100103000 T rx_io_gate'
fi
if grep -qx '#define RX_HAS_THREADS 1' "$pe/rx_linked.h"; then
    nm "$pe/platform.elf" | grep -qx 'ffffff8100102f80 T rx_thread_job'
    if nm "$pe/platform.elf" | grep -E ' T rx_coop_(step|yield)$'; then
        echo 'Unexpected cooperative test binding in a threaded PE' >&2
        exit 1
    fi
fi
test -z "$(nm -u "$pe/platform.elf")"
objcopy -O binary "$pe/platform.elf" "$pe/platform.bin"
python3 - "$pe/platform.bin" "$OUT/modules/pe_hash.h" <<'PY'
import hashlib, sys
from pathlib import Path
image=Path(sys.argv[1]).read_bytes()
if len(image)>28672 or image[:4]!=bytes.fromhex("f30f1efa"):
    raise SystemExit("Invalid fixed guest entry")
checksum=hashlib.sha256(image).digest()
Path(sys.argv[2]).write_text("#define RX_PE_BYTES %d\n#define RX_PE_SHA256 {%s}\n" %
    (len(image),",".join(hex(b) for b in checksum)))
PY
