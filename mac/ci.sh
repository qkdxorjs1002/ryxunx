#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Only used on fresh public GitHub runners, with no credentials in the checkout.
set -euo pipefail
stage=$1
shift
log=$(mktemp "${RUNNER_TEMP:-/tmp}/ryxunx.XXXXXX")
if "$@" 2>&1 | tee "$log"; then
    echo "::notice title=$stage::Completed on $(uname -m)"
else
    # The GitHub API for a public repo exposes annotations even if a log
    # archive is unavailable. Keep the first compiler diagnostic actionable.
    python3 - "$stage" "$log" <<'PY'
import sys, re
stage, path = sys.argv[1:]
lines = open(path, errors="replace").read().splitlines()
errors = [s for s in lines if re.search(r"error:|failed:|not found|cannot |No such file|undefined symbols|fatal:|\*\*\*|unrecognized|unknown architecture", s, re.I)]
diagnostics = list(dict.fromkeys(s.strip() for s in lines if re.search(
    r"\berror:|undefined symbols|(?:^|\s)(?:ld|ld64): (?!warning:)", s, re.I)))
for s in list(dict.fromkeys(diagnostics[:6] + errors[:2] + lines[-2:]))[:10]:
    print("::error title=" + stage + "::" + s.strip()[:400].replace("%", "%25"))
PY
    exit 1
fi
