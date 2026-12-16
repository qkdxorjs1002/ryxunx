#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Expand the local Intel BaseSystem image for QEMU without mounting it."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import uuid
import zlib

from tahoe import ROOT, require


def gpt(header, table, lba, backup):
    require(len(header) == 512 and header[:8] == b"EFI PART", "missing GPT header")
    size, crc = struct.unpack_from("<II", header, 12)
    require(92 <= size <= 512, "GPT header length")
    data = header[:16] + bytes(4) + header[20:size]
    require(zlib.crc32(data) == crc, "bad GPT header CRC")
    require(struct.unpack_from("<QQ", header, 24) == (lba, backup), "wrong GPT positions")
    count, stride, checksum = struct.unpack_from("<III", header, 80)
    require(count * stride == len(table) and stride >= 128 and len(table) == 16384,
            "unexpected GPT table layout")
    require(zlib.crc32(table) == checksum, "bad partition table CRC")
    require(uuid.UUID(bytes_le=table[:16]) == uuid.UUID("7c3457ef-0000-11aa-aa11-00306543ecac"),
            "first partition must be APFS")
    require(not any(table[stride:]), "expected a single APFS partition")
    return struct.unpack_from("<QQ", table, 32)


def validate(raw):
    size = raw.stat().st_size
    require(1048576 <= size <= 4 << 30 and size % 512 == 0, "invalid recovery size")
    last = size//512 - 1
    with raw.open("rb") as f:
        require(f.read(512)[510:] == b"\x55\xaa", "bad protective MBR")
        header, table = f.read(512), f.read(16384)
        start, end = gpt(header, table, 1, last)
        require(34 <= start <= end < last - 32, "partition outside GPT")
        f.seek(-33*512, 2)
        require(f.read(16384) == table, "inconsistent backup GPT")
        require(gpt(f.read(512), table, last, 1) == (start, end), "backup mismatch")
        f.seek(start*512)
        magic, unit, blocks = struct.unpack_from("<4sIQ", f.read(4096), 32)
        require(magic == b"NXSB" and unit in (4096, 16384) and
                unit * blocks == (end - start + 1) * 512, "APFS geometry mismatch")


def volume_id(seven, dmg):
    # The APFS volume UUID is independent of the GPT and container UUIDs.
    with subprocess.Popen([seven, "l", "-slt", str(dmg)], stdout=subprocess.PIPE,
                          text=True, errors="replace") as proc:
        try:
            metadata = proc.stdout.read(32768)
        finally:
            if proc.poll() is None:
                proc.terminate()
    match = re.search(r"^volume_name: macOS Base System\s+vol_uuid: ([\da-fA-F]{32})$", metadata, re.M)
    require(match, "Base System volume UUID not found")
    return str(uuid.UUID(hex=match[1])).upper()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("media", type=Path)
    parser.add_argument("--seven", default=shutil.which("7zz") or shutil.which("7z"))
    opts = parser.parse_args()
    d = opts.media.resolve()
    require(d != ROOT and ROOT not in d.parents, "keep recovery media outside the repo")
    require(opts.seven, "7-Zip with APFS support is required")
    dmg = d / "x86_64BaseSystem.dmg"
    disk = d / "BaseSystem.raw"
    identity = d / "BaseSystem.uuid"
    vol = volume_id(opts.seven, dmg)
    if disk.exists() or identity.exists():
        require(disk.is_file() and identity.is_file() and not disk.is_symlink() and
                not identity.is_symlink() and identity.read_text() == vol,
                "existing recovery does not match. Use a new directory")
        validate(disk)
    else:
        with tempfile.TemporaryDirectory(dir=d) as temp:
            raw = Path(temp) / "BaseSystem.raw"
            # 7-Zip emits these six DMG runs in physical order and checks their CRCs.
            with raw.open("xb") as stream:
                subprocess.run([opts.seven, "x", "-so", "-tdmg", str(dmg)], stdout=stream, check=True)
            validate(raw)
            raw.rename(disk)
            with identity.open("x") as f:
                f.write(vol)
    with disk.open("rb") as f:
        print(disk.name, disk.stat().st_size, hashlib.file_digest(f, "sha256").hexdigest())


if __name__ == "__main__":
    main()
