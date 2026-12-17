# SPDX-License-Identifier: GPL-2.0-only
"""Prepare loader inputs from an offline, verified, private Tahoe trial."""
import argparse
import os
from pathlib import Path
import sys
import plistlib
import struct
import tempfile

from boot import checkpoint, installer, preboot, private_vm

check = preboot.check
SYSTEM = ("25G429", "26.7.4")
ROOT = "/usr/standalone/OS.dmg.root_hash"
MANIFEST = ROOT+".x86legacyap.im4m"


def der(blob, tag):
    """One bounded DER element. No indefinite or non-minimal lengths."""
    check(len(blob) >= 2 and blob[0] == tag, "unexpected payload element")
    size, pos = blob[1], 2
    if size >= 128:
        n = size-128
        check(1 <= n <= 3 and len(blob) >= pos+n and blob[pos], "invalid DER length")
        size = int.from_bytes(blob[pos:pos+n],"big")
        check(size >= 128, "non-minimal length")
        pos += n
    check(size > 0 and pos+size <= len(blob), "short payload")
    return blob[pos:pos+size], blob[pos+size:]


def snapshot(root, manifest):
    """Identify the first xsys root digest, as selected by the Intel booter.

    This reads the envelope, never edits the digest or signature. Image4
    and APFS inside XNU must authenticate the reference and the snapshot.
    """
    obj, rest = der(manifest,0x30)
    kind, _ = der(obj,0x16)
    check(not rest and kind == b"IM4M","invalid Intel root manifest")
    obj, rest = der(root,0x30)
    check(not rest, "trailing root data")
    for wanted in (b"IM4P",b"xsys",b"0"):
        kind, obj = der(obj,0x16)
        check(kind == wanted,"unexpected root payload")
    data, rest = der(obj,4)
    check(not rest and len(data)==208 and struct.unpack_from("<4I",data)==(2,0,1,32),
          "unsupported xsys root format")
    digest = data[16:48]
    check(any(digest) and not any(data[48:80]),"invalid snapshot reference")
    return "com.apple.os.update-"+digest.hex().upper()


def payload(volume, path):
    entry = installer.asset(volume,path,8192)
    blob = entry.read(entry.size)
    check(len(blob)==entry.size, "short Intel startup asset")
    return blob


def prepare(folder, trial, pristine, stage, media, lease):
    import pyfsapfs
    check(bool(trial),"an existing disposable trial is required")
    base = checkpoint.source_folder(folder,trial)
    vmid = private_vm.prepare(base, pristine, create=False)
    image = base/"target.raw"
    with tempfile.TemporaryDirectory(dir=folder.parent,prefix="kc-check.") as tmp:
        identity, mode = installer.verify(image,media,Path(tmp),lease=lease,installed=True,normal_only=True)
        check(mode=="tahoe-start", "normal installed system required")
    with preboot.offline(image, lease) as fd:
        slices = preboot.containers(fd)
        check(len(slices)==1, "one APFS container is required")
        container = pyfsapfs.container()
        container.open_file_object(slices[0],mode="r")
        try:
            volumes = [v for v in container.volumes if not v.is_locked()]
            volume, prefix, group, version = installer.select_system(volumes, normal_only=True)
            check(identity == group and version == SYSTEM,"different Preboot group or build")
            system, = [preboot.identifier(v.identifier) for v in volumes if v.name=="ryxunx"]
            check(system != group, "ambiguous root volume")
            root = payload(volume,prefix+ROOT)
            manifest = payload(volume,prefix+MANIFEST)
            archive = installer.asset(volume,prefix+"/usr/standalone/i386/EfiLoginUI/appleLogo.efires",1 << 20)
            logo = archive.read(archive.size)
            check(len(logo) == archive.size, "short startup resource")
        finally:
            container.close()
    name = snapshot(root,manifest)
    stage.mkdir(mode=0o700)
    # These values stay in the private, transient initramfs. They are
    # passed as separate module arguments, never evaluated as a script.
    for filename, data in (("root",root),("manifest",manifest),("group",group),("appleLogo.efires",logo),
                           ("id",vmid),("system",system),("snapshot",name)):
        with (stage/filename).open("xb") as f:
            f.write(data if isinstance(data,bytes) else data.encode("ascii")+b"\n")
    print("RX VERIFIED 25G429 Preboot group, xsys root, Intel manifest and snapshot reference")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("folder",type=Path)
    p.add_argument("pristine",type=Path)
    p.add_argument("stage",type=Path)
    p.add_argument("--lease",type=int,required=True)
    a = p.parse_args()
    os.umask(0o077)
    if os.geteuid()==0 or a.lease < 3:
        p.error("use a private VM lease as the lab owner")
    try:
        prepare(a.folder,os.environ.get("RX_TRIAL"),a.pristine,a.stage,
                Path("../local-media").resolve(),a.lease)
    except (ValueError, OSError, plistlib.InvalidFileException) as exc:
        sys.exit("RX HALT rejected installed volume input ("+type(exc).__name__+")")


if __name__ == "__main__":
    main()
