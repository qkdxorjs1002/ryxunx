#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Acquire Apple's Tahoe InstallAssistant and extract the original support disk.
No installation, privileged mounts, patching, or repository writes.
"""
import argparse
import gzip
import hashlib
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import tempfile
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
import zlib

ROOT = Path(__file__).resolve().parents[1]
CATALOG = "https://swscan.apple.com/content/catalogs/others/index-26-15-14-13-12-10.16-10.15-10.14-10.13-10.12-10.11-10.10-10.9-mountainlion-lion-snowleopard-leopard.merged-1.sucatalog.gz"
HEADER = struct.Struct("<4sIBBBBQQQ")
BLOCK = struct.Struct("<I32s")


def require(test, why):
    if not test:
        raise ValueError(why)


def apple(url):
    parsed = urllib.parse.urlsplit(url)
    require(parsed.scheme == "https" and parsed.hostname in
            {"swcdn.apple.com", "swscan.apple.com", "swdist.apple.com"},
            "Expected the official Apple software update service")
    return url


def fetch_bytes(url, limit=16 << 20):
    with urllib.request.urlopen(apple(url), timeout=45) as stream:
        apple(stream.url)
        data = stream.read(limit + 1)
        require(len(data) <= limit, "oversized metadata")
        return data


def resolve(catalog, product):
    products = plistlib.loads(gzip.decompress(catalog))["Products"]
    packages = products[product]["Packages"]
    def find(name):
        return next(q for q in packages if q["URL"].endswith("/" + name))
    pkg = find("InstallAssistant.pkg")
    meta = find("com_apple_MobileAsset_MacSoftwareUpdate.plist")
    return pkg, meta


def validate_meta(raw):
    assets = plistlib.loads(raw)["Assets"]
    intel = [a for a in assets if any(m.startswith("Mac-") for m in a.get("SupportedDeviceModels", []))]
    require(intel, "No Intel Mac board identifiers")
    version, build = intel[0]["OSVersion"], intel[0]["Build"]
    require(re.fullmatch(r"26\.\d+(?:\.\d+)?", version) and
            re.fullmatch(r"25[A-Z]\d+[a-z]?", build), "Expected stable Tahoe assets")
    return version, build


def chunks(raw):
    magic, size, ver, algo, fmt, reserved, count, start, end = HEADER.unpack_from(raw)
    require((magic, size, ver, algo, fmt, reserved) == (b"CNKL", HEADER.size, 1, 1, 2, 0),
            "unsupported Apple integrity data")
    require(start == size and end == start + BLOCK.size * count and end + 32 == len(raw),
            "invalid integrity data length")
    require(hashlib.sha256(raw[:end]).digest() == raw[end:], "corrupt block list")
    return list(BLOCK.iter_unpack(raw[start:end]))


def verify(path, pkg, raw):
    require(path.stat().st_size == pkg["Size"], "package length mismatch")
    require(len(raw) == pkg["IntegrityDataSize"], "integrity data length mismatch")
    sha256 = hashlib.sha256()
    blocks = chunks(raw)
    require(sum(size for size, _ in blocks) == pkg["Size"], "incomplete block coverage")
    with path.open("rb") as f:
        # The catalog identifies the XAR's compressed table of contents.
        # The separate CNKL covers every byte, including the payload.
        magic, hdr, ver, size, _, algorithm = struct.unpack(">4sHHQQI", f.read(28))
        require((magic, hdr, ver, algorithm) == (b"xar!", 28, 1, 1) and 0 < size <= 16 << 20,
                "unsupported XAR hash format")
        digest = hashlib.sha1(f.read(size)).digest()
        require(f.read(20) == digest and digest.hex() == pkg["Digest"].lower(),
                "catalog/XAR table digest mismatch")
        f.seek(0)
        for i, (size, expected) in enumerate(blocks):
            require(0 < size <= 64 << 20, "invalid chunk size")
            data = f.read(size)
            require(len(data) == size and hashlib.sha256(data).digest() == expected,
                    f"package chunk {i} failed verification")
            sha256.update(data)
    print(f"Verified {len(blocks)} chunks, SHA-256 {sha256.hexdigest()}", flush=True)


def support(pkg, out):
    with pkg.open("rb") as src:
        magic, hdr, ver, size, uncompressed, _ = struct.unpack(">4sHHQQI", src.read(28))
        require((magic, hdr, ver) == (b"xar!", 28, 1) and max(size, uncompressed) <= 16 << 20,
                "unsupported XAR directory")
        raw = zlib.decompressobj().decompress(src.read(size), uncompressed + 1)
        require(len(raw) == uncompressed, "invalid XAR directory length")
        entries = [e for e in ET.fromstring(raw).findall("toc/file") if e.findtext("name") == "SharedSupport.dmg"]
        require(len(entries) == 1, "expected one support disk")
        record = entries[0].find("data")
        base, length = (int(record.findtext(k)) for k in ("offset", "length"))
        require(base >= 0 and length > 0 and hdr + size + base + length <= pkg.stat().st_size,
                "support disk outside the verified package")
        require(record.find("encoding").get("style") == "application/octet-stream" and
                int(record.findtext("size")) == length, "unsupported disk encoding")
        check = record.find("extracted-checksum")
        require(check.get("style") in ("sha1", "sha256"), "unknown disk checksum")
        digest = hashlib.new(check.get("style"))
        dst = out / "SharedSupport.dmg"
        if dst.exists():
            with dst.open("rb") as f:
                for part in iter(lambda: f.read(4 << 20), b""):
                    digest.update(part)
            require(digest.hexdigest() == check.text, "conflicting existing disk")
        else:
            require(shutil.disk_usage(out).free > length, "insufficient space for disk")
            src.seek(hdr + size + base)
            with tempfile.NamedTemporaryFile(dir=out, delete=False) as tmp:
                temp = Path(tmp.name)
                remaining = length
                while remaining:
                    part = src.read(min(4 << 20, remaining))
                    require(part, "short disk image")
                    digest.update(part)
                    tmp.write(part)
                    remaining -= len(part)
            require(digest.hexdigest() == check.text, "support disk checksum mismatch")
            temp.rename(dst)
        print(f"Verified {dst.name} bytes={length} {digest.name}={digest.hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--product", default="142-74223")
    parser.add_argument("--offline", action="store_true", help="Verify an existing local download")
    parser.add_argument("--extract", action="store_true")
    args = parser.parse_args()
    require(re.fullmatch(r"\d{3}-\d{5}", args.product), "invalid product")
    out = args.out.resolve()
    require(out != ROOT and ROOT not in out.parents, "choose a directory outside this repository")
    out.mkdir(mode=0o700, parents=True, exist_ok=True)
    def metadata(name, url):
        path = out / name
        if not path.exists() and not args.offline:
            data = fetch_bytes(url)
            with path.open("xb") as f:
                f.write(data)
        return path.read_bytes()
    pkg, meta = resolve(metadata("catalog.gz", CATALOG), args.product)
    version, build = validate_meta(metadata(args.product + ".plist", meta["URL"]))
    print("Apple Tahoe", version, build, pkg["Size"], flush=True)
    raw = metadata("InstallAssistant.integrityDataV1", pkg["IntegrityDataURL"])
    filename = out / f"InstallAssistant-{version}-{build}.pkg"
    if not filename.exists() and not args.offline:
        partial = filename.with_suffix(".pkg.part")
        have = partial.stat().st_size if partial.exists() else 0
        require(shutil.disk_usage(out).free > pkg["Size"] - have, "insufficient package space")
        if have < pkg["Size"]:
            subprocess.run(["curl", "--fail", "--retry", "3", "--proto", "=https",
                            "--continue-at", "-", "--output", str(partial), apple(pkg["URL"])], check=True)
        verify(partial, pkg, raw)
        partial.rename(filename)
    else:
        verify(filename, pkg, raw)
    if args.extract:
        support(filename, out)


if __name__ == "__main__":
    main()
