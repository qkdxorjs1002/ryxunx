#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read the Intel update files in an official, locally verified Apple asset."""
import argparse
import hashlib
import lzma
from pathlib import Path
import struct
import tempfile
import zipfile

from tahoe import ROOT, require


def exactly(f, length):
    data = f.read(length)
    require(len(data) == length, "truncated stream")
    return data


def pbzx(f, size):
    tag, chunk_size = struct.unpack(">4sQ", exactly(f, 12))
    require(tag == b"pbzx" and 0 < chunk_size <= (32 << 20), "unsupported payload")
    count = 12
    while count < size:
        plain, n = struct.unpack(">QQ", exactly(f, 16))
        count += 16 + n
        require(count <= size and n <= chunk_size * 2 and plain <= chunk_size, "bad PBZX length")
        buf = exactly(f, n)
        if buf.startswith(b"\xfd7zXZ\x00"):
            decoder = lzma.LZMADecompressor(memlimit=256<<20)
            buf = decoder.decompress(buf, max_length=plain+1)
            require(decoder.eof and not decoder.unused_data, "truncated XZ stream")
        require(len(buf) == plain, "incorrect expanded size")
        yield buf
    require(count == size, "incomplete payload")


def read_base(f, size):
    tag, ctrl, length, diff, data, sha = struct.unpack("<8s4Q20s", exactly(f, 60))
    # Full installers have no delta or control stream. A real delta
    # requires its original base and must not be treated as a full image.
    require(tag == b"BXDIFF50" and ctrl == diff == 0 and data == size-60,
            "not a standalone BaseSystem")
    require(0 < length < 4 << 30, "unexpected BaseSystem size")
    digest = hashlib.sha1()
    done = 0
    for buf in pbzx(f, data):
        done += len(buf)
        require(done <= length, "BaseSystem overflow")
        digest.update(buf)
        yield buf
    require(done == length and digest.digest() == sha, "BaseSystem digest mismatch")


def stage(z, key, out, base=False):
    info = z.getinfo("AssetData/" + key)
    require(0 < info.file_size <= 4 << 30, "unexpected file length")
    with z.open(info) as f, tempfile.NamedTemporaryFile(dir=out.parent, delete=False) as temp:
        name = Path(temp.name)
        try:
            digest = hashlib.sha256()
            data = read_base(f, info.file_size) if base else iter(lambda: f.read(1<<20), b"")
            for buf in data:
                digest.update(buf)
                temp.write(buf)
            require(not f.read(1), "unexpected tail")
            temp.close()
            if out.exists():
                with out.open("rb") as check:
                    existing = hashlib.file_digest(check, "sha256").digest()
                require(existing == digest.digest(), "conflicting file " + out.name)
            else:
                name.rename(out)
            print(out.name, out.stat().st_size, digest.hexdigest(), flush=True)
        finally:
            temp.close()
            name.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("asset", type=Path)
    args = parser.parse_args()
    dst = args.asset.resolve().parent
    require(dst != ROOT and ROOT not in dst.parents, "keep all Apple assets outside the repository")
    with zipfile.ZipFile(args.asset) as z:
        stage(z, "boot/System/Library/KernelCollections/BootKernelExtensions.kc", dst/"BootKernelExtensions.kc")
        stage(z, "usr/standalone/update/ramdisk/x86_64SURamDisk.dmg", dst/"x86_64SURamDisk.dmg")
        stage(z, "payloadv2/basesystem_patches/x86_64BaseSystem.dmg", dst/"x86_64BaseSystem.dmg", True)


if __name__ == "__main__":
    main()
