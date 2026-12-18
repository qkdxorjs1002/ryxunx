#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Host checks plus optional on-screen Linux/FKI tests. No device installs.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
export OUT=${OUT:-$PWD/build} XNU_SRC=${XNU_SRC:-${OUT:-$PWD/build}/xnu}
case ${1:-} in
    ''|--vm) ;;
    *) echo "Usage: bash tools/check.sh [--vm]" >&2; exit 2 ;;
esac
for script in boot/*.sh host/*.sh hosted/*.sh hosted/*-init hosted/sleep-test mac/*.sh tools/*.sh vm/*.sh vm/gpu/*.sh vm/gpu/venus-fki vm/init vm/battery-enable vm/venus-init ryxunx-diag; do
    bash -n "$script"
done
mkdir -p "$OUT"
bash tools/fetch.sh --xnu
if [[ -n ${RX_LAB:-} && -d $RX_LAB/intel-xnu-ref/.git && -s ${KDIR:-}/Module.symvers ]]; then
    # Run the same GNU patch series in the same order as a fresh boot.
    # A diff can parse in Git yet fail when applied with zero fuzz.
    (
        tmp=$(mktemp -d "$OUT/check-intel.XXXXXXXX")
        trap 'rm -rf -- "$tmp"' EXIT
        bash hosted/modules.sh "$tmp" check-patches
    )
fi
python3 -m unittest discover -s tests -v
cc -std=gnu11 -Wall -Wextra -Werror -O2 hosted/digitizer_test.c -o "$OUT/digitizer-test"
"$OUT/digitizer-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 hosted/hci_test.c -o "$OUT/hci-test"
"$OUT/hci-test"
cc -std=c11 -Wall -Wextra -Werror -O2 -Iupstream/gpu/xnu-drm -Ilinux -Ixnu \
    hosted/venus_client_test.c -o "$OUT/venus-client-test"
"$OUT/venus-client-test" >"$OUT/venus-client-test.log"
grep -F 'RX PASS user-client' "$OUT/venus-client-test.log"
cc -std=gnu11 -Wall -Wextra -Werror -O2 vm/att_test.c -o "$OUT/att-peer-test"
"$OUT/att-peer-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 -fsyntax-only hosted/power_button.c
cc -std=gnu11 -Wall -Wextra -Werror -O2 xnu/topology_test.c -o "$OUT/topology"
"$OUT/topology"
cc -std=gnu11 -Wall -Wextra -Werror -O2 xnu/local_test.c -o "$OUT/local-test"
"$OUT/local-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 xnu/development/madt_test.c -o "$OUT/madt-test"
"$OUT/madt-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 xnu/clock_test.c -o "$OUT/clock-test"
"$OUT/clock-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 -Iupstream/xnu-patches/include \
    xnu/io_abi_test.c -o "$OUT/io-abi-test"
"$OUT/io-abi-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 -Ilinux -Iupstream/xnu-patches/include \
    xnu/pe/att_test.c -o "$OUT/att-test"
"$OUT/att-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 -pthread -Ilinux xnu/power_test.c -o "$OUT/power-test"
"$OUT/power-test"
cc -std=gnu11 -Wall -Wextra -Werror -O2 xnu/xsave_test.c -o "$OUT/xsave-test"
"$OUT/xsave-test"
bash tools/pe-test.sh
bash tools/memory-test.sh
bash tools/console-test.sh
bash tools/display.sh
bash boot/build.sh
if [[ -n ${XNU_IMAGE:-} ]]; then "$OUT/inspect-xnu" "$XNU_IMAGE"; fi
echo 'RX PASS source, topology, platform, display, loader and diagnostic checks'
if [[ ${1:-} != --vm ]]; then exit 0; fi

bash vm/build.sh
result=$(mktemp -d "$OUT/check.XXXXXX")
for shape in landscape portrait; do
    rc=0
    PANEL=$shape bash vm/run.sh 2>&1 | tee "$result/$shape.log" || rc=$?
    if [[ -f $OUT/guest-kernel.log ]]; then
        cp "$OUT/guest-kernel.log" "$result/$shape-kernel.log"
    fi
    if ((rc)); then
        echo "Linux $shape check failed ($rc). See $result." >&2
        exit "$rc"
    fi
done
echo "RX PASS both visible Linux VM orientations. Logs in $result"
