#!/usr/bin/env python3
# SPDX-License-Identifier: APSL-2.0
"""Create a private, persistent sparse VM target. Refuse to adopt other media."""
from pathlib import Path
import os
import shutil
import stat
import sys
import uuid

SIZE = 128 << 30


def regular(path, size):
    st = path.lstat()
    if not (stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and st.st_uid == os.getuid()
            and st.st_size == size and stat.S_IMODE(st.st_mode) == 0o600):
        raise ValueError(f"Unexpected file type, owner, permissions or size for {path.name}")


def prepare(path, pristine, *, create=True):
    """Never truncate an existing file. Reject alternate paths, links and partial setups."""
    if not path.is_absolute() or path.resolve() != path or "," in str(path):
        raise ValueError("Use a private path with no symlinks or commas")
    if not path.exists():
        if not create:
            raise ValueError("The VM has no existing disk")
        path.mkdir(mode=0o700)
        with (path/"vmid").open("xb") as f:
            f.write(uuid.uuid4().bytes_le)
        with (path/"vars.fd").open("xb") as f, pristine.open("rb") as source:
            shutil.copyfileobj(source, f)
        with (path/"target.raw").open("xb") as f:
            f.truncate(SIZE)
    st = path.lstat()
    if not (stat.S_ISDIR(st.st_mode) and st.st_uid == os.getuid()
            and stat.S_IMODE(st.st_mode) == 0o700):
        raise ValueError("The VM directory must be private")
    regular(path/"vmid", 16)
    regular(path/"vars.fd", pristine.stat().st_size)
    regular(path/"target.raw", SIZE)
    return str(uuid.UUID(bytes_le=(path/"vmid").read_bytes()))


if __name__ == "__main__":
    if os.getuid() == 0:
        raise SystemExit("Use an unprivileged WSL or Linux user")
    os.umask(0o077)
    print(prepare(Path(sys.argv[1]), Path(sys.argv[2])))
