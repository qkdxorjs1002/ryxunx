# SPDX-License-Identifier: GPL-2.0-or-later
"""All binary inputs below are fake format fixtures. Never execute them."""
from pathlib import Path
import io
import plistlib
import struct
import tarfile
import unittest
from unittest.mock import patch

from tools import metal_payload as pack


def fake(kind):
    return (struct.pack("<8I",0xfeedfacf,0x1000007,3,kind,1,16,0,0) +
            struct.pack("<4I",0x1d,16,48,12) + bytes.fromhex("fade0cc0")+bytes(8))


class MetalPair(unittest.TestCase):
    def setUp(self):
        self.items={"rxmetal":fake(2),pack.PLUGIN:fake(8),pack.INFO:b"public-info",
                    pack.SIGNATURE:plistlib.dumps(dict(files2={},rules={}))}
        source=patch.object(pack,"PUBLIC")
        source.start().read_bytes.return_value=b"public-info"
        self.addCleanup(source.stop)

    def test_roundtrip_and_type(self):
        blob=pack.archive(self.items)
        self.assertEqual(pack.extract(blob),self.items)
        for name, value in (("rxmetal",fake(8)),(pack.PLUGIN,fake(2)),
                            ("rxmetal",fake(2)[:-1]),("rxmetal",bytes(99)),
                            (pack.INFO,b"other"),(pack.SIGNATURE,plistlib.dumps({"log":1})),
                            ("other",b"not allowed")):
            with self.subTest(name=name), self.assertRaises(ValueError):
                pack.extract(pack.archive({**self.items,name:value}))
        with self.assertRaises(ValueError):
            pack.extract(blob+b"trailing bytes")
        with self.assertRaises(ValueError):
            pack.extract(pack.archive(dict(reversed(list(self.items.items())))))

    def test_links_paths_and_duplicates(self):
        for name,kind in (("rxmetal",tarfile.SYMTYPE),("../other",tarfile.REGTYPE),
                          (pack.INFO,tarfile.LNKTYPE),("rxmetal",tarfile.REGTYPE)):
            sink=io.BytesIO()
            with tarfile.open(fileobj=sink,mode="w") as z:
                entry=tarfile.TarInfo(name)
                entry.type=kind
                z.addfile(entry)
                z.addfile(entry)
            with self.assertRaises(ValueError):
                pack.extract(sink.getvalue())

    def test_client_and_signature_are_mandatory(self):
        for index in (4,16,20,32,36,40,48):
            data=bytearray(fake(2))
            data[index]^=0xff
            with self.subTest(offset=index),self.assertRaises(ValueError):
                pack.executable(bytes(data),2)
