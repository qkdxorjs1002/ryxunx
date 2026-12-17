#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Receive an encrypted public XNU development build in a private Linux lab.

Supply the plaintext SHA-256 from the intended workflow run's build notice.
The archive is never extracted into the source tree or executed.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import tempfile
import zipfile

LIMIT = 128 << 20


def require(valid, issue):
    if not valid:
        raise ValueError(issue)


def encrypted(archive):
    with zipfile.ZipFile(archive) as z:
        require(z.namelist() == ["ryxunx-xnu.age"], "expected one encrypted kernel")
        info = z.infolist()[0]
        require(info.file_size <= LIMIT + (1 << 20), "kernel archive too large")
        require(info.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED),
                "unexpected compression")
        blob = z.read(info)
        require(blob.startswith(b"age-encryption.org/v1\n-> X25519 "),
                "unexpected encryption format")
        return blob


def validate(data, expected):
    require(32 <= len(data) <= LIMIT, "invalid kernel length")
    require(re.fullmatch("[a-f0-9]{64}", expected) and
            hashlib.sha256(data).hexdigest() == expected, "kernel SHA-256 mismatch")
    magic, cpu, _, kind, n, size = struct.unpack_from("<6I", data)
    require((magic, cpu, kind) == (0xfeedfacf, 0x1000007, 2), "not an x86_64 Mach-O executable")
    require(1 <= n <= 4096 and 8*n <= size <= len(data)-32, "invalid load command table")
    require(b"Darwin Kernel Version " in data and b"DEVELOPMENT_X86_64" in data,
            "not a development kernel")


def receive(archive, identity, expected, output):
    key = identity.lstat()
    require(stat.S_ISREG(key.st_mode) and not key.st_mode & 0o077 and
            key.st_uid == os.getuid(), "only an owner-readable age identity is supported")
    data = subprocess.run(["age", "-d", "-i", str(identity)], input=encrypted(archive),
                          stdout=subprocess.PIPE, timeout=60, check=True).stdout
    validate(data, expected)
    lab = output.resolve()
    require(lab != Path(__file__).resolve().parents[1] and
            Path(__file__).resolve().parents[1] not in lab.parents, "choose a private folder outside Git")
    lab.mkdir(mode=0o700, parents=True, exist_ok=True)
    require(lab.stat().st_uid == os.getuid() and not lab.stat().st_mode & 0o077,
            "the output folder must be private")
    target = lab / "kernel.compile-check"
    with tempfile.TemporaryDirectory(dir=lab) as tmp:
        temp = Path(tmp) / "plaintext"
        temp.write_bytes(data)
        temp.chmod(0o600)
        os.link(temp, target)
    print(f"RX VERIFIED encrypted XNU test build bytes={len(data)} sha256={expected}")
    print("Public header fallback. Development VM tests only.")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("archive", type=Path)
    cli.add_argument("--identity", required=True, type=Path)
    cli.add_argument("--sha256", required=True)
    cli.add_argument("--output", required=True, type=Path)
    args = cli.parse_args()
    os.umask(0o077)
    try:
        receive(args.archive, args.identity, args.sha256, args.output)
    except (OSError, zipfile.BadZipFile, ValueError, subprocess.SubprocessError) as error:
        raise SystemExit(f"Kernel import failed ({error})")


if __name__ == "__main__":
    main()
