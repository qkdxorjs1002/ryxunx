#!/usr/bin/env python3
# SPDX-License-Identifier: APSL-2.0
"""Take a verified offline copy of ryxunx's own private QEMU disk and UEFI state."""
from pathlib import Path
import argparse
import errno
import os
import re
import shutil
import subprocess
import sys
import tempfile

if __package__:
    from . import preboot, private_vm
else:
    import preboot, private_vm


def extents(fd):
    size = os.fstat(fd).st_size
    offset = 0
    while offset < size:
        try:
            start = os.lseek(fd,offset,os.SEEK_DATA)
        except OSError as error:
            if error.errno == errno.ENXIO:
                return
            raise
        end = os.lseek(fd,start,os.SEEK_HOLE)
        if not offset <= start < end <= size:
            raise ValueError("Invalid disk file extent")
        yield start,end
        offset = end


def compare(source, target):
    """Compare the union of both sets of allocated pages, including new data in old holes."""
    if os.fstat(source).st_size != os.fstat(target).st_size:
        raise ValueError("Checkpoint size changed")
    limit = 0
    copied = 0
    for start,end in sorted([*extents(source),*extents(target)]):
        start = max(start,limit)
        while start < end:
            length = min(end-start,4<<20)
            data = os.pread(source,length,start)
            if len(data) != length or data != os.pread(target,length,start):
                raise ValueError("Checkpoint disk mismatch")
            copied += length
            start += length
        limit = max(limit,end)
    return copied


MARKER = b"ryxunx checkpoint v1\n"


def source_folder(folder, trial=None):
    base = Path(os.path.abspath(folder))
    if base.name != "tahoe-vm" or base.resolve()!=base or not base.is_dir():
        raise ValueError("Expected the lab's private tahoe-vm directory")
    if Path(__file__).resolve().parents[1] in (base,*base.parents):
        raise ValueError("Checkpoints must stay outside the repository")
    original = base
    if trial is not None:
        if not re.fullmatch("trial[.][a-z0-9_]{8}", trial):
            raise ValueError("Invalid trial name")
        base = original/trial/"tahoe-vm"
        if base.resolve() != base or not base.is_dir():
            raise ValueError("Not a private trial")
        private_vm.regular(base/"complete", len(MARKER))
        if (base/"complete").read_bytes() != MARKER:
            raise ValueError("Trial is incomplete")
    return base


def checkpoint(folder, pristine, fork=None, trial=None):
    original = source_folder(folder)
    base = source_folder(original, trial)
    if fork is not None:
        if not re.fullmatch("checkpoint[.][a-z0-9_]{8}", fork):
            raise ValueError("Invalid checkpoint name")
        base = base/fork
        if base.resolve() != base or not base.is_dir():
            raise ValueError("Not a private checkpoint")
        private_vm.regular(base/"complete", len(MARKER))
        if (base/"complete").read_bytes() != MARKER:
            raise ValueError("Checkpoint is incomplete")
    source = base/"target.raw"
    with preboot.offline(source) as fd:
        private_vm.prepare(base,pristine,create=False)
        if len(preboot.containers(fd))!=1:
            raise ValueError("Expected a single APFS container")
        blocks = os.fstat(fd).st_blocks*512
        if shutil.disk_usage(base).free < blocks+(2<<30):
            raise ValueError("Insufficient space for a private checkpoint")
        if fork is None:
            copied = Path(tempfile.mkdtemp(dir=base, prefix="checkpoint."))
            print("Private checkpoint", copied.name, flush=True)
        else:
            # A new persistent branch gets its own UEFI state and disk.
            # Never attach the checkpoint itself as writable media.
            parent = Path(tempfile.mkdtemp(dir=original, prefix="trial."))
            copied = parent/"tahoe-vm"
            copied.mkdir(mode=0o700)
            print("New trial", parent.name, flush=True)
        for name in ("vmid","vars.fd"):
            with (base/name).open("rb") as src, (copied/name).open("xb") as dest:
                data=src.read()
                dest.write(data)
                dest.flush()
                os.fsync(dest.fileno())
            if (copied/name).read_bytes()!=data:
                raise ValueError("UEFI checkpoint mismatch")
        subprocess.run(["/usr/bin/cp","--sparse=always","--reflink=auto","--",
                        source,copied/"target.raw"],check=True)
        private_vm.regular(copied/"target.raw",private_vm.SIZE)
        with (copied/"target.raw").open("rb") as target:
            os.fsync(target.fileno())
            verified=compare(fd,target.fileno())
        # Write the completion marker last. Never reuse a partial copy.
        with (copied/"complete").open("xb") as marker:
            marker.write(MARKER)
            marker.flush()
            os.fsync(marker.fileno())
        dir_fd = os.open(copied,os.O_RDONLY|os.O_DIRECTORY)
        try:
            os.fsync(dir_fd)
        finally:
            os.close(dir_fd)
        print("RX VERIFIED private sparse disk and UEFI",verified,"bytes compared")
        return copied


if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument("folder",type=Path)
    cli.add_argument("pristine",type=Path)
    cli.add_argument("--fork", help="clone a completed checkpoint into a new private trial")
    cli.add_argument("--trial", help="source trial when saving or cloning a checkpoint")
    opts=cli.parse_args()
    if os.geteuid()==0:
        sys.exit("Use the ordinary lab account")
    os.umask(0o077)
    try:
        checkpoint(opts.folder,opts.pristine,opts.fork,opts.trial)
    except (ValueError,OSError,subprocess.CalledProcessError) as error:
        sys.exit(f"Cannot checkpoint VM ({error})")
