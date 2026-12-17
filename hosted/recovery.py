# SPDX-License-Identifier: GPL-2.0-only
"""Prepare only the matching, disposable Apple Intel recovery system."""
import hashlib
import os
from pathlib import Path
import plistlib
import shutil
import stat
import sys
import uuid

from boot import preboot, installer
from hosted.system import SYSTEM, check

# Raw GPT obtained by expanding the six DMG runs of the official Intel
# 25G429 BaseSystem. This is independent of any installed volume or VM ID.
BYTES = 1491109376
DIGEST = "076964e3f167454cd4f8a21bfb0cee0b1039804a792ba15e49d46c8ea2cf0e87"


def copy_media(src, dest):
    st = src.lstat()
    check(src.resolve()==src and stat.S_ISREG(st.st_mode) and st.st_size==BYTES and
          not src.is_symlink(), "Not the verified Intel BaseSystem")
    with src.open("rb") as source, dest.open("xb") as disk:
        check(os.path.samestat(st,os.fstat(source.fileno())), "Changed recovery file")
        shutil.copyfileobj(source,disk,1<<20)
    with dest.open("rb") as disk:
        check(hashlib.file_digest(disk,"sha256").hexdigest()==DIGEST,"Recovery source mismatch")
    dest.chmod(0o400)


def prepare(root):
    import pyfsapfs
    stage = root/"root/boot"
    check(os.geteuid()!=0 and root.is_absolute() and root.resolve()==root and
          root.name.startswith("hosted.") and root.stat().st_uid==os.getuid() and
          stat.S_IMODE(root.stat().st_mode)==0o700 and (root/"root").resolve()==root/"root",
          "Expected private VM scratch directory")
    raw = root/"BaseSystem.raw"
    copy_media(Path("../local-media").resolve()/"BaseSystem.raw", raw)
    with preboot.offline(raw) as fd:
        parts = preboot.containers(fd)
        check(len(parts)==1, "Unexpected recovery partition map")
        container = pyfsapfs.container()
        container.open_file_object(parts[0],mode="r")
        try:
            vol, = [v for v in container.volumes if not v.is_locked() and v.name=="macOS Base System"]
            identity = preboot.identifier(vol.identifier)
            info = installer.asset(vol,"/System/Library/CoreServices/SystemVersion.plist",16384)
            version = plistlib.loads(info.read(info.size))
            check((version.get("ProductBuildVersion"),version.get("ProductVersion"))==SYSTEM,
                  "Unexpected BaseSystem build")
            check(installer.asset(vol,"/sbin/launchd",16<<20).size>32, "No recovery init")
            asset = installer.asset(vol,"/usr/standalone/i386/EfiLoginUI/appleLogo.efires",1<<20)
            logo = asset.read(asset.size)
            check(len(logo)==asset.size, "Truncated startup logo")
        finally:
            container.close()
    stage.mkdir(mode=0o700)
    (stage/"system").write_text(identity+"\n",encoding="ascii")
    (stage/"id").write_text(str(uuid.uuid4()).upper()+"\n",encoding="ascii")
    (stage/"appleLogo.efires").write_bytes(logo)
    print("RX VERIFIED private Intel BaseSystem 25G429 GPT and APFS, no installed disk")


if __name__ == "__main__":
    os.umask(0o077)
    try:
        prepare(Path(sys.argv[1]))
    except (ValueError,OSError,plistlib.InvalidFileException) as exc:
        sys.exit("RX HALT rejected recovery input ("+type(exc).__name__+")")
