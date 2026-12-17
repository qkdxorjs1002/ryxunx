#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Assemble local Intel recovery media from Apple's complete InstallAssistant."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from tahoe import ROOT, require

ZIP = re.compile(r"^Path = (Shared Support/com_apple_MobileAsset_MacSoftwareUpdate/"
                 r"([0-9a-f]{40,64}\.zip))\nFolder = -\nSize = ([0-9]+)$", re.M)


def full_asset(listing):
    hits = [(path, name, int(size)) for path, name, size in ZIP.findall(listing)
            if 4 << 30 < int(size) <= 64 << 30]
    require(len(hits) == 1, "expected one full Apple software update archive")
    return hits[0]


def unpack(seven, directory):
    disk = directory / "SharedSupport.dmg"
    require(disk.is_file() and not disk.is_symlink(), "expected a local support image")
    listing = subprocess.check_output([seven, "l", "-slt", str(disk)], text=True, errors="replace")
    member, name, size = full_asset(listing)
    dst = directory / name
    require(not dst.is_symlink(), "refusing archive symlink")
    with tempfile.TemporaryDirectory(dir=directory) as scratch:
        new = Path(scratch) / name
        if dst.exists():
            require(dst.is_file() and dst.stat().st_size == size, "conflicting existing archive")
        else:
            require(shutil.disk_usage(directory).free > size + (4 << 30),
                    "insufficient space for the update and recovery disk")
        cmd = [seven, "e", "-so", "-spd", str(disk), member]
        # Reuse a local archive only after bytewise verification against
        # the validated support disk. Never use a glob to select a ZIP.
        done = 0
        with (dst.open("rb") if dst.exists() else new.open("xb")) as archive, \
                subprocess.Popen(cmd, stdout=subprocess.PIPE) as proc:
            try:
                for part in iter(lambda: proc.stdout.read(4 << 20), b""):
                    done += len(part)
                    require(done <= size, "oversized update archive")
                    if archive.writable():
                        archive.write(part)
                    else:
                        require(archive.read(len(part)) == part, "update archive mismatch")
            except BaseException:
                proc.terminate()
                raise
            require(proc.wait() == 0 and done == size, "short update archive")
        if new.exists():
            os.link(new, dst)
    return dst


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("directory", type=Path)
    cli.add_argument("--offline", action="store_true")
    cli.add_argument("--seven", default=shutil.which("7zz") or shutil.which("7z"))
    args = cli.parse_args()
    os.umask(0o077)
    dest = args.directory.resolve()
    require(dest != ROOT and ROOT not in dest.parents, "store all Apple files outside Git")
    require(args.seven, "7-Zip with HFS+ and APFS is required")
    command = [sys.executable, str(ROOT/"tools"/"tahoe.py"), str(dest), "--extract"]
    if args.offline:
        command.append("--offline")
    subprocess.run(command, check=True)
    asset = unpack(args.seven, dest)
    subprocess.run([sys.executable, str(ROOT/"tools"/"intel_assets.py"), str(asset)], check=True)
    subprocess.run([sys.executable, str(ROOT/"tools"/"recovery.py"), str(dest),
                    "--seven", args.seven], check=True)
    # Verify the runtime disk matches the current DMG, even on a rerun.
    with subprocess.Popen([args.seven, "x", "-so", "-tdmg", str(dest/"x86_64BaseSystem.dmg")],
                          stdout=subprocess.PIPE) as proc:
        expanded = hashlib.file_digest(proc.stdout, "sha256").digest()
        require(proc.wait() == 0, "failed to verify the recovery disk")
    with (dest/"BaseSystem.raw").open("rb") as disk:
        require(expanded == hashlib.file_digest(disk, "sha256").digest(), "raw recovery disk mismatch")
    print("RX PASS local package, update asset, Intel recovery, GPT and expanded disk")


if __name__ == "__main__":
    main()
