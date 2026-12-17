#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build a read-only installer volume locally. Does not install or accept terms."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zlib

from intel_assets import exactly, pbzx
from tahoe import ROOT, chunks, require, resolve, validate_meta, verify

APP = "Install macOS Tahoe.app"
SUPPORT = "SharedSupport.dmg"
PRODUCT = "142-74223"


def inputs(directory):
    package, _ = resolve((directory/"catalog.gz").read_bytes(), PRODUCT)
    version, build = validate_meta((directory/(PRODUCT + ".plist")).read_bytes())
    filename = directory/f"InstallAssistant-{version}-{build}.pkg"
    require(filename.is_file() and not filename.is_symlink(), "need the official package")
    integrity = (directory/"InstallAssistant.integrityDataV1").read_bytes()
    require(len(integrity) == package["IntegrityDataSize"], "incomplete integrity data")
    return filename, package, integrity


def payload(src):
    magic, hdr, ver, size, total, algorithm = struct.unpack(">4sHHQQI", exactly(src, 28))
    require((magic, hdr, ver, algorithm) == (b"xar!", 28, 1, 1)
            and 0 < size <= 16 << 20 and 0 < total <= 16 << 20, "expected Tahoe XAR")
    packed = exactly(src, size)
    require(hashlib.sha1(packed).digest() == exactly(src, 20), "XAR table mismatch")
    decoder = zlib.decompressobj()
    raw = decoder.decompress(packed, total + 1)
    require(len(raw) == total and decoder.eof and not decoder.unused_data, "invalid XAR table")
    files = [x for x in ET.fromstring(raw).findall("toc/file") if x.findtext("name") == "Payload"]
    require(len(files) == 1, "expected one installer payload")
    part = files[0].find("data")
    offset, length = (int(part.findtext(tag)) for tag in ("offset", "length"))
    require(20 <= offset and 0 < length <= 128 << 20
            and part.find("encoding").get("style") == "application/octet-stream"
            and length == int(part.findtext("size")), "unknown payload layout")
    src.seek(hdr + size + offset)
    check = part.find("archived-checksum")
    require(check.get("style") in ("sha1", "sha256"), "unsupported payload checksum")
    data = exactly(src, length)
    require(hashlib.new(check.get("style"), data).hexdigest() == check.text,
            "bad payload checksum")
    return data


def extract_app(package, work):
    import io
    archive = work/"installer.cpio"
    with package.open("rb") as src, archive.open("xb") as dst:
        stream = payload(src)
        for chunk in pbzx(io.BytesIO(stream), len(stream)):
            require(dst.tell() + len(chunk) <= 512 << 20, "installer app too large")
            dst.write(chunk)
    # Use libarchive's path checks, with no restore of archive ownership.
    # Never invoke the package's install scripts.
    tree = work/"tree"
    tree.mkdir()
    old = os.umask(0o022)
    try:
        subprocess.run(["bsdtar", "--no-same-owner", "-xf", str(archive), "-C", str(tree)],
                       check=True)
    finally:
        os.umask(old)
    app = tree/"Applications"/APP
    require(app.resolve() == app and app.is_dir(), "missing installer application")
    for f in tree.rglob("*"):
        require(f.resolve().is_relative_to(tree) and (f.is_file() or f.is_dir()),
                "unexpected installer resource")
    require(os.access(app/"Contents/MacOS/InstallAssistant", os.X_OK)
            and (app/"Contents/_CodeSignature/CodeResources").is_file(),
            "missing installer executable or signature")
    return app


def support_extent(file, length):
    """Read the APM and xorriso's contiguous HFS+ catalog and data fork.

    Limit supported formats deliberately. A successful ISO listing alone can
    conceal a 32-bit length truncation in the HFS+ view mounted by macOS.
    """
    file.seek(0)
    require(exactly(file, 4) == b"ER\x02\x00", "expected a 512-byte APM")
    file.seek(512)
    entries = []
    count = 1
    for i in range(1, 65):
        if i > count:
            break
        record = exactly(file, 512)
        n, first, blocks = struct.unpack_from(">3I", record, 4)
        require(record[:2] == b"PM" and 1 <= n <= 64 and (i == 1 or n == count),
                "invalid partition map")
        count = n
        if record[48:80].rstrip(b"\0") == b"Apple_HFS":
            entries.append((first * 512, blocks * 512))
    require(len(entries) == 1, "expected one HFS+ partition")
    start, size = entries[0]
    require(start > count * 512 and start + size <= length, "truncated HFS+ partition")
    file.seek(start + 1024)
    volume = exactly(file, 512)
    block, total = struct.unpack_from(">II", volume, 40)
    require(volume[:4] == b"H+\0\x04" and block == 2048 and total * block == size,
            "unexpected HFS+ geometry")

    def extent(data, off):
        length, _, blocks, first, count = struct.unpack_from(">Q4I", data, off)
        require(first and 0 < length <= count * block and blocks == count
                and first + count <= total, "invalid or fragmented HFS+ file")
        return start + first * block, length

    pos, size = extent(volume, 272)
    require(40 <= size <= 32 << 20, "invalid catalog size")
    file.seek(pos)
    catalog = exactly(file, size)
    stride = struct.unpack_from(">H", catalog, 32)[0]
    require(512 <= stride <= 32768 and stride & (stride-1) == 0 and size % stride == 0,
            "invalid catalog node size")
    matches = []
    for j in range(0, size, stride):
        node = catalog[j:j+stride]
        if node[8] != 0xff:  # kBTLeafNode
            continue
        n = struct.unpack_from(">H", node, 10)[0]
        limit = stride - 2*(n+1)
        require(limit >= 14, "oversized catalog node")
        for i in range(n):
            off, end = (struct.unpack_from(">H", node, stride - 2*k)[0] for k in (i+1, i+2))
            require(14 <= off and off+8 <= end <= limit, "invalid catalog record")
            keysize, _, units = struct.unpack_from(">HIH", node, off)
            data = off+keysize+2
            require(keysize == 6 + 2*units and data+2 <= end, "bad HFS+ catalog key")
            if (node[off+8:data] == SUPPORT.encode("utf-16be")
                    and node[data:data+2] == b"\0\x02"):
                require(data+248 <= end, "short catalog file")
                matches.append(extent(node, data+88))
    require(len(matches) == 1, "expected a single SharedSupport data fork")
    return matches[0]


def validate_image(image, package, integrity):
    with image.open("rb") as disk:
        offset, length = support_extent(disk, os.fstat(disk.fileno()).st_size)
        parts = chunks(integrity)
        require(length == package["Size"] == sum(n for n, _ in parts), "HFS+ file size mismatch")
        disk.seek(offset)
        for index, (size, digest) in enumerate(parts):
            require(0 < size <= 64 << 20 and hashlib.sha256(exactly(disk, size)).digest() == digest,
                    f"installer volume: damaged chunk {index}")
    print(f"RX PASS HFS+ installer bytes={length} verified_chunks={len(parts)}", flush=True)


def build(directory, output):
    package, meta, integrity = inputs(directory)
    require(not output.exists() and not output.is_symlink(), "output already exists")
    require(shutil.disk_usage(output.parent).free > meta["Size"] + (1 << 30),
            "insufficient space for the full installer")
    verify(package, meta, integrity)
    with tempfile.TemporaryDirectory(dir=output.parent) as staging:
        work = Path(staging)
        app = extract_app(package, work)
        image = work/"installer.iso"
        # Apple's link_shared_support action links the complete package
        # to this path, including the original XAR header and signatures.
        require(not any(c in str(app) + str(package) for c in "=\n\\"),
                "unsupported character in xorriso graft path")
        subprocess.run(["xorriso", "-as", "mkisofs", "-iso-level", "3", "-R", "-uid", "0",
                        "-gid", "0", "-V", "RYXUNX_TAHOE", "-hfsplus",
                        "-hfsplus-block-size", "2048", "-graft-points", "-o", str(image),
                        f"/{APP}={app}", f"/{APP}/Contents/SharedSupport/{SUPPORT}={package}"],
                       check=True)
        image.chmod(stat.S_IRUSR)
        validate_image(image, meta, integrity)
        os.link(image, output)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("directory", type=Path)
    cli.add_argument("image", type=Path)
    cli.add_argument("--check", action="store_true", help="verify only the packaged HFS+ data fork")
    args = cli.parse_args()
    os.umask(0o077)
    require(os.getuid() != 0, "use an unprivileged account")
    directory = args.directory.resolve()
    image = args.image.absolute()
    require(not directory.is_relative_to(ROOT) and not image.resolve().is_relative_to(ROOT)
            and image.resolve() == image and not image.is_symlink(), "use local paths outside Git")
    if args.check:
        _, meta, integrity = inputs(directory)
        validate_image(image, meta, integrity)
    else:
        build(directory, image)


if __name__ == "__main__":
    main()
