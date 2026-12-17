#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build an offline diagnostic source kit from a fixed list of tracked files."""
import argparse
import hashlib
from pathlib import Path
import re
import stat
import subprocess
import zipfile

ROOT=Path(__file__).resolve().parents[1]
FILES=("COPYING","Collect.cmd","ryxunx-diag","tools/collect.py","tools/events.py",
       "mac/Check-Desktop.command","mac/desktop.js",
       "docs/diagnostics.ko.md")


def git(*args):
    return subprocess.check_output(["git",*args],cwd=ROOT)


def pack(output):
    rev=git("rev-parse","--verify","HEAD").decode().strip()
    if not re.fullmatch("[0-9a-f]{40}",rev):
        raise ValueError("unexpected revision")
    sources={"REVISION":(rev+"\n").encode()}
    for path in FILES:
        src=git("show",rev+":"+path)
        if b"\0" in src or len(src)>256*1024:
            raise ValueError("expected a small source file")
        if path=="Collect.cmd":
            src=src.replace(b"\r\n",b"\n").replace(b"\n",b"\r\n")
        name="README.ko.md" if path.startswith("docs/") else path
        sources[name]=src
    output.mkdir(parents=True,exist_ok=True)
    dest=output/f"ryxunx-diag-{rev[:10]}.zip"
    with zipfile.ZipFile(dest,"x") as archive:
        for name,data in sources.items():
            entry=zipfile.ZipInfo("ryxunx-diag/"+name)
            entry.create_system=3
            mode=0o755 if name in ("ryxunx-diag","mac/Check-Desktop.command") else 0o644
            entry.external_attr=(stat.S_IFREG|mode)<<16
            archive.writestr(entry,data,compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(dest) as archive:
        if archive.testzip() or len(archive.namelist())!=len(sources):
            raise ValueError("bad kit")
        for name,data in sources.items():
            if archive.read("ryxunx-diag/"+name)!=data:
                raise ValueError("incorrect source")
    return dest


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory",type=Path)
    path=pack(parser.parse_args().directory)
    print(path.name,hashlib.sha256(path.read_bytes()).hexdigest())
