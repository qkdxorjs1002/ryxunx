#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Include only the interpreter and distribution standard library, never
# user's site packages or application paths. The guest is disposable.
set -euo pipefail
stage=$1
[[ -n $stage && -d $stage/bin && -d $stage/proc ]] || exit 2
mkdir -p "$stage/opt/ryxunx/tools"
cp tools/{collect,events}.py "$stage/opt/ryxunx/tools/"
cp vm/diag-check.py "$stage/opt/ryxunx/"
python3 -I -S - "$stage" <<'PY'
from pathlib import Path
import shutil, sys, sysconfig, zipfile, subprocess, platform, json, secrets, re, stat, argparse
stage = Path(sys.argv[1])
src = Path(sysconfig.get_path("stdlib")).resolve()
if not src.name.startswith("python3.") or sys.prefix != sys.base_prefix:
    raise SystemExit("Use a system CPython 3 installation")
target = stage/"usr/lib"/src.name
shutil.copy2(Path(sys.executable).resolve(),stage/"bin/python3")
skip={"site-packages","dist-packages","__pycache__","test","tests","ensurepip","venv","idlelib","turtledemo"}
def copy_std(folder):
    for p in folder.iterdir():
        if p.is_symlink() or p.name in skip:
            continue
        if p.is_dir():
            copy_std(p)
        elif p.suffix == ".py":
            dst = target/p.relative_to(src)
            dst.parent.mkdir(mode=0o755,parents=True,exist_ok=True)
            shutil.copy2(p,dst)
copy_std(src)
(target/"lib-dynload").mkdir(parents=True,exist_ok=True)
for module in list(sys.modules.values()):
    path = Path(getattr(module,"__file__","") or "")
    if path.suffix == ".so" and path.parent == src/"lib-dynload":
        shutil.copy2(path,target/"lib-dynload"/path.name)
PY
# Local dynamic dependencies of this trusted interpreter and its built-in extensions.
find "$stage/usr/lib" -type f -name '*.so' > "$stage/ext-list"
{
    ldd "$stage/bin/python3"
    while read -r lib; do ldd "$lib"; done < "$stage/ext-list"
} | awk '$2 == "=>" && $3 ~ /^\// {print $3}' | sort -u > "$stage/py-libs"
while read -r lib; do cp -L "$lib" "$stage/lib/"; done < "$stage/py-libs"
rm "$stage/ext-list" "$stage/py-libs"
