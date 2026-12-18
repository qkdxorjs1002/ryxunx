# SPDX-License-Identifier: GPL-2.0-or-later
"""A single encrypted Intel test pair, never a general archive or installer."""
from __future__ import annotations

import argparse
import hashlib
import io
import os
from pathlib import Path
import plistlib
import re
import stat
import struct
import subprocess
import sys
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = "XnuCpuMetal.bundle/Contents/"
PLUGIN = BUNDLE+"MacOS/XnuCpuMetal"
INFO = BUNDLE+"Info.plist"
SIGNATURE = BUNDLE+"_CodeSignature/CodeResources"
FILES = ("rxmetal", PLUGIN, INFO, SIGNATURE)
ENCRYPTED = "ryxunx-metal.age"
LIMIT = 32 << 20
PUBLIC = ROOT/"upstream/gpu/xnu-cpu-metal/src/xnu-cpu-metal-bundle/Info.plist"


def require(test, reason):
    if not test:
        raise ValueError(reason)


def executable(blob, kind):
    require(32 <= len(blob) <= LIMIT, "unexpected Mach-O size")
    magic,cpu,_,filetype,n,total = struct.unpack_from("<6I",blob)
    require((magic,cpu,filetype)==(0xfeedfacf,0x1000007,kind),
            "expected a thin Intel program or plug-in")
    require(1<=n<=2048 and 8*n<=total<=len(blob)-32, "invalid command table")
    offset=32
    signatures=0
    for _ in range(n):
        require(offset+8<=32+total,"truncated load command")
        op,size=struct.unpack_from("<II",blob,offset)
        require(size>=8 and not size%8 and offset+size<=32+total,"bad command size")
        if op==0x1d:
            require(size==16,"bad code signature command")
            pos,count=struct.unpack_from("<II",blob,offset+8)
            require(pos>=32+total and count>=12 and pos+count<=len(blob) and
                    blob[pos:pos+4]==bytes.fromhex("fade0cc0"), "missing code signature")
            signatures+=1
        if op in (0xc,0x80000018,0x8000001f,0x80000023,0x20):
            require(size>=24,"bad library reference")
            start=struct.unpack_from("<I",blob,offset+8)[0]
            require(24<=start<size,"library name offset")
            name,sep,_=blob[offset+start:offset+size].partition(bytes(1))
            require(sep and name.startswith((b"/System/Library/",b"/usr/lib/")) and
                    b".." not in name.split(b"/"),"unexpected library")
        offset+=size
    require(offset==32+total and signatures==1,"invalid Intel signature layout")


def validate(items):
    require(set(items)==set(FILES),"unexpected package members")
    executable(items["rxmetal"],2)
    executable(items[PLUGIN],8)
    require(items[INFO]==PUBLIC.read_bytes(),"Info.plist differs from pinned source")
    require(0<len(items[SIGNATURE])<=131072,"unexpected resource manifest")
    sig=plistlib.loads(items[SIGNATURE])
    require(isinstance(sig,dict) and set(sig)<=set(("files","files2","rules","rules2"))
            and "files2" in sig,"unknown signature manifest")


def archive(items):
    output=io.BytesIO()
    with tarfile.open(fileobj=output,mode="w",format=tarfile.USTAR_FORMAT) as out:
        for name,data in items.items():
            entry=tarfile.TarInfo(name)
            entry.size=len(data)
            entry.mode=0o700 if name in ("rxmetal",PLUGIN) else 0o600
            out.addfile(entry,io.BytesIO(data))
    result=output.getvalue()
    require(len(result)<=LIMIT,"test pair too large")
    return result


def extract(blob):
    require(0<len(blob)<=LIMIT,"invalid payload length")
    items={}
    with tarfile.open(fileobj=io.BytesIO(blob),mode="r:") as inp:
        for m in inp:
            require(m.name in FILES and m.name not in items and m.type==tarfile.REGTYPE
                    and not m.linkname and not m.pax_headers and not m.sparse and
                    0<m.size<=len(blob)-m.offset_data,"unsafe or repeated package entry")
            items[m.name]=inp.extractfile(m).read()
    validate(items)
    require(blob==archive({n:items[n] for n in FILES}),"noncanonical payload")
    return items


def seal():
    require(sys.platform=="darwin" and os.getenv("GITHUB_ACTIONS")=="true","Intel runner only")
    key=os.environ["RX_RECIPIENT"]
    require(re.fullmatch("age1[023456789acdefghjklmnpqrstuvwxyz]{58}",key),"invalid recipient")
    temp=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    root=temp/"ryxunx-metal"
    require(root.is_dir() and not root.is_symlink(),"missing build directory")
    paths=[p for p in root.rglob("*") if p.is_symlink() or not p.is_dir()]
    require({p.relative_to(root).as_posix() for p in paths}==set(FILES) and
            all(stat.S_ISREG(p.lstat().st_mode) and p.stat().st_nlink==1 and
                0<p.stat().st_size<=LIMIT for p in paths),"unexpected output tree")
    items={name:(root/name).read_bytes() for name in FILES}
    validate(items)
    data=archive(items)
    with (temp/ENCRYPTED).open("xb") as out:
        subprocess.run(["age","-r",key],input=data,stdout=out,check=True,timeout=60)
    print("::notice title=Intel test pair::RX_RENDERER_SHA256="+hashlib.sha256(data).hexdigest())


def receive(outer, key, digest, parent):
    require(re.fullmatch("[a-f0-9]{64}",digest),"invalid digest")
    owner=key.lstat()
    require(stat.S_ISREG(owner.st_mode) and owner.st_uid==os.getuid() and
            not owner.st_mode & 0o077,"expected private identity")
    require(outer.is_file() and not outer.is_symlink() and
            outer.stat().st_size<=LIMIT+(2<<20),"invalid envelope")
    with zipfile.ZipFile(outer) as z:
        require(z.namelist()==[ENCRYPTED],"expected only an encrypted test pair")
        member=z.infolist()[0]
        require(0<member.file_size<=LIMIT+(1<<20) and member.compress_type in
                (zipfile.ZIP_STORED,zipfile.ZIP_DEFLATED),"invalid ciphertext size")
        encrypted=z.read(member)
    require(encrypted.startswith(b"age-encryption.org/v1\n-> X25519 "),"unexpected encryption")
    data=subprocess.run(["age","-d","-i",str(key)],input=encrypted,stdout=subprocess.PIPE,
                        timeout=60,check=True).stdout
    require(hashlib.sha256(data).hexdigest()==digest,"Intel test pair SHA-256 mismatch")
    extract(data)
    require(parent.resolve()==parent.absolute() and parent!=ROOT and ROOT not in parent.parents,
            "private directory required")
    parent.mkdir(mode=0o700,parents=True,exist_ok=True)
    meta=parent.stat()
    require(meta.st_uid==os.getuid() and not meta.st_mode & 0o077,"private directory permissions")
    target=parent/(digest+".tar")
    with target.open("xb") as f:
        f.write(data)
    print("RX VERIFIED encrypted Intel app and plug-in, retained locally")


if __name__=="__main__":
    os.umask(0o077)
    parser=argparse.ArgumentParser(description=__doc__)
    sub=parser.add_subparsers(dest="action",required=True)
    sub.add_parser("seal")
    recv=sub.add_parser("receive")
    recv.add_argument("archive",type=Path)
    recv.add_argument("--identity",type=Path,required=True)
    recv.add_argument("--sha256",required=True)
    recv.add_argument("--output",type=Path,required=True)
    args=parser.parse_args()
    if args.action=="seal":
        seal()
    else:
        receive(args.archive,args.identity,args.sha256,args.output)
