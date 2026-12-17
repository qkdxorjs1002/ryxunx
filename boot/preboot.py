#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Inspect GPT/APFS startup volumes on an offline regular-file VM image.

No mounts, FUSE, raw devices or host block I/O. Refuse to inspect the live
installer target while the per-VM lock is held. File contents are never sent
to the diagnostics archive.
"""
import argparse
import contextlib
import fcntl
import os
import re
from pathlib import Path
import stat
import struct
import uuid
import zlib

SECTOR = 512
APFS = uuid.UUID("7c3457ef-0000-11aa-aa11-00306543ecac")


def check(ok, why):
    if not ok:
        raise ValueError(why)


class Slice:
    """Bound libfsapfs reads to one validated GPT partition."""

    def __init__(self, fd, start, length):
        self.fd, self.start, self.length, self.pos = fd, start, length, 0

    def seek(self, offset, whence=0):
        check(whence in (0, 1, 2), "invalid seek")
        new = (0, self.pos, self.length)[whence] + offset
        check(0 <= new <= self.length, "seek outside APFS")
        self.pos = new
        return new

    def tell(self):
        return self.pos

    def read(self, n=-1):
        remaining = self.length - self.pos
        n = remaining if n < 0 else min(remaining, n)
        check(n <= 64 << 20, "unbounded read")
        data = os.pread(self.fd, n, self.start + self.pos)
        self.pos += len(data)
        return data


def table(fd, index, other):
    h = os.pread(fd, SECTOR, index*SECTOR)
    check(len(h) == SECTOR and h[:8] == b"EFI PART", "GPT signature")
    size, crc = struct.unpack_from("<II", h, 12)
    check(92 <= size <= SECTOR, "GPT header length")
    check(zlib.crc32(h[:16] + bytes(4) + h[20:size]) == crc, "GPT header CRC")
    here, there, first, last = struct.unpack_from("<4Q", h, 24)
    pos, count, stride, crc = struct.unpack_from("<QIII", h, 72)
    check((here, there) == (index, other), "GPT LBAs")
    check(0 < count <= 4096 and stride in (128, 256, 512), "GPT entries")
    length = count * stride
    sectors = (length + SECTOR - 1) // SECTOR
    check(2 + sectors <= first <= last < max(here, there) - sectors, "GPT usable range")
    check(pos == (2 if index == 1 else index-sectors), "unexpected table location")
    data = os.pread(fd, length, SECTOR*pos)
    check(len(data) == length and zlib.crc32(data) == crc, "GPT partition CRC")
    return data, stride, first, last, h[56:72]


def containers(fd):
    st = os.fstat(fd)
    check(stat.S_ISREG(st.st_mode) and (1 << 20) <= st.st_size <= 512 << 30
          and not st.st_size % SECTOR, "expected VM disk file")
    end = st.st_size // SECTOR - 1
    primary = table(fd, 1, end)
    check(primary == table(fd, end, 1), "backup GPT differs")
    entries, stride, minimum, maximum, _ = primary
    ranges = []
    parts = []
    for i in range(0, len(entries), stride):
        kind = uuid.UUID(bytes_le=entries[i:i+16])
        if not kind.int:
            continue
        a, b = struct.unpack_from("<2Q", entries, i+32)
        check(minimum <= a <= b <= maximum, "partition outside disk")
        check(all(b < lo or a > hi for lo, hi in ranges), "overlapping partitions")
        ranges.append((a, b))
        if kind == APFS:
            part = Slice(fd, SECTOR*a, SECTOR*(b-a+1))
            head = part.read(4096)
            magic, unit, blocks = struct.unpack_from("<4sIQ", head, 32)
            check(magic == b"NXSB" and unit in (4096, 16384)
                  and 0 < blocks*unit <= part.length, "invalid APFS geometry")
            part.seek(0)
            parts.append(part)
    check(parts, "no APFS partition")
    return parts


@contextlib.contextmanager
def offline(path, lease=None):
    check(path.is_absolute() and path.resolve() == path and path.is_file(), "regular disk files only")
    with contextlib.ExitStack() as stack:
        if path.name == "target.raw":
            lock = stack.enter_context((path.parent/"vmid").open("rb"))
            if lease is None:
                fcntl.flock(lock, fcntl.LOCK_SH | fcntl.LOCK_NB)
            else:
                # The launcher must keep the exclusive VM lock from disk
                # inspection until QEMU exits, with no re-open race.
                check(os.path.samestat(os.fstat(lease), os.fstat(lock.fileno())),
                      "lease belongs to a different VM")
                fcntl.flock(lease, fcntl.LOCK_EX | fcntl.LOCK_NB)
        disk = stack.enter_context(path.open("rb"))
        fcntl.lockf(disk, fcntl.LOCK_SH | fcntl.LOCK_NB)
        yield disk.fileno()


def system_info(volume, prefix=""):
    """Only the OS build and version from the standard SystemVersion record."""
    import plistlib
    node = volume.get_file_entry_by_path(prefix + "/System/Library/CoreServices/SystemVersion.plist")
    if node is None or not stat.S_ISREG(node.file_mode) or node.size > 65536:
        return None
    raw = node.read(node.size)
    check(len(raw) == node.size, "short system version")
    info = plistlib.loads(raw)
    check(isinstance(info, dict), "invalid system version record")
    build = info.get("ProductBuildVersion")
    version = info.get("ProductVersion")
    check(isinstance(build, str) and re.fullmatch(r"[0-9]{2}[A-Z][0-9a-z]{1,6}", build),
          "unexpected system build")
    check(isinstance(version, str) and re.fullmatch(r"[0-9]+(\.[0-9]+){1,2}", version),
          "unexpected system version")
    return build, version


def boot_entries(volume):
    """Walk only recognized Preboot roots. Never walk home or data directories."""
    root = volume.root_directory
    check(root.number_of_sub_file_entries <= 256, "unexpected Preboot root")
    for e in root.sub_file_entries:
        try:
            ident = str(uuid.UUID(e.name)).upper()
        except ValueError:
            continue
        if not stat.S_ISDIR(e.file_mode) or ident != e.name.upper():
            continue
        prefix = "/" + e.name
        yield ident, prefix, system_info(volume, prefix)


def entry_paths(volume, prefix, max_nodes=8192):
    """Report only boot assets. Firmware payloads and user files stay local."""
    roots = [prefix] if prefix else ["/macOS Install Data", "/.IABootFiles"]
    available = []
    for root in roots:
        start = volume.get_file_entry_by_path(root)
        if start is None or not stat.S_ISDIR(start.file_mode):
            continue
        available.append((start, root, 0))
    while available:
        parent, path, depth = available.pop()
        check(depth < 24, "invalid boot volume depth")
        max_nodes -= parent.number_of_sub_file_entries
        check(max_nodes >= 0, "boot tree over limit")
        for e in parent.sub_file_entries:
            name = e.name
            check(name not in (".", "..") and "/" not in name, "invalid path component")
            sub = path + "/" + name
            if stat.S_ISDIR(e.file_mode):
                if name not in ("usr", "private", "Users", "var"):
                    available.append((e, sub, depth+1))
            elif stat.S_ISREG(e.file_mode) and name.lower().endswith(
                    (".kc", ".efi", ".dmg", "boot.plist", "installinfo.plist",
                     "systemversion.plist", "kernelcache", "boot-manifest.plist")):
                yield sub, e.size


def read_collection(v, prefix, output, root, build):
    """Copy only an actual file-backed Intel collection from the selected Preboot tree."""
    import hashlib
    import tempfile
    loc = prefix + "/boot/System/Library/KernelCollections/BootKernelExtensions.kc"
    file = v.get_file_entry_by_path(loc)
    check(file is not None and stat.S_ISREG(file.file_mode), "missing boot kernel collection")
    check(4096 <= file.size <= 128 << 20, "unexpected collection length")
    data = file.read(file.size)
    check(len(data) == file.size and struct.unpack_from("<II", data) == (0xfeedfacf, 0x1000007)
          and struct.unpack_from("<I", data, 12)[0] == 0xc, "expected Intel MH_FILESET")
    check(output.is_absolute() and output.resolve() == output and
          Path(__file__).resolve().parents[1] not in (output, *output.parents),
          "choose a new private folder outside the checkout")
    check(not output.exists(), "refusing to replace a previously staged boot tree")
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        dest = Path(tmp)/"session"
        dest.mkdir(mode=0o700)
        (dest/"BootKernelExtensions.kc").write_bytes(data)
        (dest/"volume").write_text(root, encoding="ascii")
        (dest/"build").write_text(build, encoding="ascii")
        dest.rename(output)
    print("Staged", build, "bytes", len(data), "SHA256", hashlib.sha256(data).hexdigest())


def run(path, output=None, group=None, root=None):
    import pyfsapfs
    with offline(path) as fd:
        partitions = containers(fd)
        if output:
            check(len(partitions) == 1, "select a single-container VM disk")
        for part in partitions:
            c = pyfsapfs.container()
            c.open_file_object(part, mode="r")
            try:
                print("APFS volumes", c.number_of_volumes)
                systems, candidates = {}, []
                for v in c.volumes:
                    ident = str(uuid.UUID(v.identifier)).upper()
                    if v.is_locked():
                        print("Locked volume")
                        continue
                    info = system_info(v)
                    if info:
                        systems[ident] = info
                        print("System", ident, *info)
                    if v.name == "Preboot":
                        for key, prefix, build in boot_entries(v):
                            print("Preboot", key, *(build or ("no-version",)))
                            for file, size in entry_paths(v, prefix):
                                print(" ", repr(file[len(prefix):]), size)
                            if build and (not group or key == group):
                                candidates.append((key, v, prefix, build))
                    else:
                        for name, size in entry_paths(v, ""):
                            print("Install media", ident, repr(name), size)
                if output:
                    check(len(candidates) == 1, "need one versioned Preboot folder or --group")
                    key, v, prefix, build = candidates[0]
                    match = root or key
                    check(systems.get(match) == build, "system UUID/build mismatch, verify --root")
                    check(build[1].split(".")[0] == "26", "only Tahoe is supported")
                    read_collection(v, prefix, output, match, build[0])
            finally:
                c.close()


def identifier(value):
    return str(uuid.UUID(value)).upper()


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("image", type=Path)
    cli.add_argument("--stage", type=Path, help="new private directory for the Intel boot collection")
    cli.add_argument("--group", type=identifier, help="Preboot UUID folder")
    cli.add_argument("--root", type=identifier, help="system volume UUID")
    args = cli.parse_args()
    os.umask(0o077)
    try:
        run(Path(os.path.abspath(args.image)),
            Path(os.path.abspath(args.stage)) if args.stage else None, args.group, args.root)
    except (OSError, ValueError) as exc:
        raise SystemExit(f"Cannot inspect VM disk ({exc})")
