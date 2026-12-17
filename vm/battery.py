# SPDX-License-Identifier: GPL-2.0-only
"""ACPI power stimulus for the disposable QEMU guest only."""
from pathlib import Path
import os
import stat
import struct
import sys

SIZE = 1 << 20
DISCHARGE = (0, 1, 7200, 36000, 11400)
CHARGE = (1, 2, 12400, 36480, 11850)


def telemetry(folder, charge=False, create=False):
    path = folder / "battery.bin"
    if not folder.name.startswith("qemu.") or folder.resolve(strict=True) != folder:
        raise ValueError("not a VM scratch folder")
    parent = folder.stat()
    if (not stat.S_ISDIR(parent.st_mode) or parent.st_uid != os.getuid()
            or stat.S_IMODE(parent.st_mode) != 0o700):
        raise ValueError("VM scratch folder must be private")
    flags = os.O_WRONLY | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK
    fd = os.open(path, flags | (os.O_EXCL | os.O_CREAT if create else 0), 0o600)
    try:
        st = os.fstat(fd)
        if (st.st_uid != os.getuid() or st.st_nlink != 1 or not stat.S_ISREG(st.st_mode)
                or stat.S_IMODE(st.st_mode) != 0o600 or st.st_size != (0 if create else SIZE)):
            raise ValueError("unexpected battery register file")
        if create:
            os.ftruncate(fd, SIZE)
        raw = struct.pack("<5I", *(CHARGE if charge else DISCHARGE))
        if os.pwrite(fd, raw, 0) != len(raw):
            raise OSError("short telemetry write")
    finally:
        os.close(fd)


if __name__ == "__main__":
    telemetry(Path(sys.argv[1]).absolute(), create=True)
