# SPDX-License-Identifier: GPL-2.0-only
"""Receive a single measured, locally built BootKC via stdin in the private VM lab."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import sys
import tempfile

from hosted.image import check, fileset
from hosted.reloc import local_pointers

LIMIT = 256 << 20


def private_folder(path):
    check(path.is_absolute() and path.resolve()==path, "A private, non-linked path is required")
    if not path.exists():
        path.mkdir(mode=0o700)
    info = path.lstat()
    check(stat.S_ISDIR(info.st_mode) and info.st_uid==os.getuid() and
          stat.S_IMODE(info.st_mode)==0o700, "Expected an owner-only directory")


def receive(stream, lab, expected):
    check(re.fullmatch(r"[0-9a-f]{64}",expected), "Expected one lowercase SHA-256")
    check(lab.is_dir() and lab.resolve()==lab and lab.stat().st_uid==os.getuid() and
          not lab.stat().st_mode & 0o022 and
          not any((p/".git").exists() for p in (lab,*lab.parents)), "Unsafe VM lab")
    root = lab/"hosted"
    private_folder(root)
    output = root/expected
    private_folder(output)
    dest = output/"BootKC.kc"
    check(not dest.exists() and not dest.is_symlink(), "Collection already present")
    # Exclusive hard-link publication is atomic even if another transfer
    # finishes while the stream is in flight. Never overwrite an input.
    with tempfile.TemporaryDirectory(dir=output,prefix="receive.") as tmp:
        partial = Path(tmp)/"BootKC.part"
        total = 0
        digest = hashlib.sha256()
        with partial.open("xb") as f:
            os.fchmod(f.fileno(),0o600)
            while True:
                block = stream.read(1 << 20)
                if not block:
                    break
                total += len(block)
                check(total<=LIMIT, "Oversized collection")
                f.write(block)
                digest.update(block)
            f.flush()
            os.fsync(f.fileno())
        check(digest.hexdigest()==expected, "Transfer digest mismatch")
        blob = partial.read_bytes()
        names = fileset(blob)
        count = len(local_pointers(blob))
        os.link(partial,dest,follow_symlinks=False)
    return len(names),count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sha256")
    args = parser.parse_args()
    if sys.platform!="linux" or os.geteuid()==0 or sys.stdin.isatty():
        parser.error("Use a regular Linux account and pipe only your private BootKC")
    os.umask(0o077)
    try:
        images,count = receive(sys.stdin.buffer,Path.home()/"ryxunx-lab",args.sha256)
    except (ValueError,OSError) as err:
        sys.exit("RX HALT "+str(err))
    print("RX VERIFIED private hosted BootKC images=%d local GOT=%d" % (images,count))


if __name__ == "__main__":
    main()
