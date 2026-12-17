# SPDX-License-Identifier: GPL-2.0-or-later
import hashlib
from pathlib import Path
import struct
import sys
import tempfile
import unittest

from tools import check_msl as msl


def library():
    table = bytearray()
    for key, stage in msl.EXPECTED.items():
        block = struct.pack("<4sH",b"NAME",len(key)) + key + b"TYPE\1\0" + bytes([stage]) + b"ENDT"
        table += struct.pack("<I",len(block)+4)+block
    header = bytearray(88)
    header[:4] = b"MTLB"
    struct.pack_into("<3Q",header,16,92+len(table),88,len(table))
    return header+struct.pack("<I",3)+table


class TestMetalLibrary(unittest.TestCase):
    def test_stages_and_digest(self):
        data = library()
        digest = hashlib.sha256(data).hexdigest()
        msl.validate(data,digest)
        with self.assertRaises(ValueError):
            msl.validate(data,"0"*64)
        for i in (0,16,24,32,88,92,96,100,102,data.index(b"TYPE")+6,len(data)-1):
            bad = data.copy()
            bad[i] ^= 255
            with self.subTest(i=i), self.assertRaises(ValueError):
                msl.validate(bad,hashlib.sha256(bad).hexdigest())

    @unittest.skipUnless(sys.platform=="linux","Linux lab file permissions")
    def test_private_directory(self):
        data = library()
        digest = hashlib.sha256(data).hexdigest()
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder).resolve()/digest/"panel.metallib"
            path.parent.mkdir(mode=0o700)
            path.write_bytes(data)
            path.chmod(0o600)
            msl.verify(path,digest)
            path.chmod(0o644)
            with self.assertRaises(ValueError):
                msl.verify(path,digest)
            path.chmod(0o600)
            (path.parent/"other").hardlink_to(path)
            with self.assertRaises(ValueError):
                msl.verify(path,digest)
