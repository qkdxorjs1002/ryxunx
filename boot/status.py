# SPDX-License-Identifier: GPL-2.0-only
"""Report an offline Tahoe boot selection without printing identifiers or changing media."""
from pathlib import Path
import argparse
import os
import plistlib
import sys
import tempfile

from . import checkpoint, installer, private_vm


def inspect(folder, pristine, media, trial=None):
    base = checkpoint.source_folder(folder,trial)
    private_vm.prepare(base,pristine,create=False)
    with tempfile.TemporaryDirectory(dir=folder.parent,prefix="preboot-check.") as temp:
        _, mode = installer.verify(base/"target.raw",media,Path(temp),installed=None)
    return mode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("pristine", type=Path)
    parser.add_argument("media", type=Path)
    args = parser.parse_args()
    if os.geteuid() == 0:
        parser.error("Use the ordinary lab account")
    os.umask(0o077)
    trial = os.environ.get("RX_TRIAL")
    try:
        mode = inspect(args.folder,args.pristine,args.media,trial)
    except BlockingIOError:
        sys.exit("VM busy. Finish the current boot before inspecting the disk.")
    except (OSError, ValueError, plistlib.InvalidFileException) as exc:
        sys.exit(f"Cannot identify a verified Preboot target ({exc})")
    print("RX VERIFIED offline Preboot assets. No guest started.")
    print("Next boot command: Run-VM.cmd", mode + (" --trial "+trial if trial else ""))


if __name__ == "__main__":
    main()
