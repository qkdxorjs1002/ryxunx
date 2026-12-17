#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify transport and the three expected MSL entries. This is not a signature verifier."""
import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import sys

EXPECTED = {b"ryx_vertex\0": 0, b"ryx_fragment\0": 1, b"ryx_words\0": 2}


def check(condition):
    if not condition:
        raise ValueError("Expected the private ryxunx Metal library")


def validate(data, digest):
    check(100 <= len(data) < 1 << 20 and hashlib.sha256(data).hexdigest() == digest)
    check(data[:4] == b"MTLB")
    size, table, length = struct.unpack_from("<3Q", data, 16)
    check(size == len(data) and 88 <= table < size-4 and 0 < length <= size-table-4)
    check(struct.unpack_from("<I",data,table)[0] == len(EXPECTED))
    pos = table+4
    end = pos+length
    found = {}
    for _ in EXPECTED:
        check(pos+21 <= end)
        entry, tag, n = struct.unpack_from("<I4sH",data,pos)
        check(tag == b"NAME" and 21+n <= entry <= end-pos)
        key = bytes(data[pos+10:pos+10+n])
        offset = pos+10+n
        check(key in EXPECTED and key not in found and data[offset:offset+6] == b"TYPE\1\0")
        found[key] = data[offset+6]
        pos += entry
        check(data[pos-4:pos] == b"ENDT")
    check(pos == end and found == EXPECTED)


def verify(path, digest):
    check(re.fullmatch("[0-9a-f]{64}",digest) and path.is_absolute() and path.resolve()==path)
    check(path.name=="panel.metallib" and path.parent.name==digest)
    check(stat.S_ISREG(path.lstat().st_mode))
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK),"rb") as source:
        info=os.fstat(source.fileno())
        check(stat.S_ISREG(info.st_mode) and info.st_nlink==1 and
              stat.S_IMODE(info.st_mode)==0o600 and info.st_uid==os.getuid())
        validate(source.read(1<<20),digest)


if __name__=="__main__":
    try:
        verify(Path(sys.argv[1]),sys.argv[2])
    except (OSError,ValueError,IndexError) as e:
        raise SystemExit("Unable to verify local Metal library ("+type(e).__name__+")") from None
    print("RX VERIFIED local metallib, three stages and SHA-256 matched")
