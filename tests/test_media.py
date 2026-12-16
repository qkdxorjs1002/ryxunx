# SPDX-License-Identifier: GPL-2.0-only
"""Format regressions. Synthetic bytes only, no Apple assets required."""
import hashlib
import io
import lzma
from pathlib import Path
import plistlib
import struct
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
sys.path.insert(0,str(ROOT/"vm"))
import intel_assets as ia
import recovery
import tahoe
import testdisk


def chunklist(content):
    entries = [content[:72],content[72:]]
    header = tahoe.HEADER.pack(b"CNKL",tahoe.HEADER.size,1,1,2,0,len(entries),
                              tahoe.HEADER.size,tahoe.HEADER.size+len(entries)*tahoe.BLOCK.size)
    body = header+b"".join(tahoe.BLOCK.pack(len(e),hashlib.sha256(e).digest()) for e in entries)
    return body+hashlib.sha256(body).digest()


def base_image(content):
    packed = lzma.compress(content)
    payload = struct.pack(">4sQQQ",b"pbzx",65536,len(content),len(packed))+packed
    return struct.pack("<8s4Q20s",b"BXDIFF50",0,len(content),0,len(payload),
                       hashlib.sha1(content).digest()) + payload


class TestMedia(unittest.TestCase):
    def setUp(self):
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder=Path(temp.name)

    def test_distribution(self):
        self.assertEqual(tahoe.apple("https://swcdn.apple.com/a"),"https://swcdn.apple.com/a")
        for bad in ("http://swcdn.apple.com/a","https://swcdn.apple.com.example.org/a",
                    "https://swcdn.apple.com@invalid.example/a","file:///tmp/local"):
            with self.assertRaises(ValueError):
                tahoe.apple(bad)
        def asset(model, version):
            return plistlib.dumps({"Assets":[{"SupportedDeviceModels":[model],
                                               "Build":"25G429","OSVersion":version}]})
        self.assertEqual(tahoe.validate_meta(asset("Mac-test","26.7.4")),("26.7.4","25G429"))
        for model,version in (("ArmOnly","26.7.4"),("Mac-test","27.0"),("Mac-test","../")):
            with self.assertRaises(ValueError):
                tahoe.validate_meta(asset(model,version))

    def test_verified_package(self):
        toc=b"synthetic test table"
        sha=hashlib.sha1(toc).digest()
        buf=struct.pack(">4sHHQQI",b"xar!",28,1,len(toc),len(toc),1)+toc+sha+b"abcde"*80
        integrity=chunklist(buf)
        meta={"Size":len(buf),"IntegrityDataSize":len(integrity),"Digest":sha.hex()}
        f=self.folder/"test.pkg"
        f.write_bytes(buf)
        tahoe.verify(f,meta,integrity)
        with self.assertRaises(ValueError):
            tahoe.verify(f,{**meta,"Digest":"00"*20},integrity)
        f.write_bytes(buf[:-1]+b"!")
        with self.assertRaisesRegex(ValueError,"chunk"):
            tahoe.verify(f,meta,integrity)
        with self.assertRaisesRegex(ValueError,"block list"):
            tahoe.chunks(integrity[:-1]+bytes([integrity[-1]^1]))
        with self.assertRaises(ValueError):
            tahoe.verify(f,{**meta,"Size":len(buf)-1},integrity)

    def test_base_and_conflicts(self):
        plain=b"archive contents"*320
        packed=base_image(plain)
        self.assertEqual(b"".join(ia.read_base(io.BytesIO(packed),len(packed))),plain)
        for index in (0,8,24,41):
            bad=bytearray(packed)
            bad[index]^=1
            with self.assertRaises(ValueError):
                list(ia.read_base(io.BytesIO(bad),len(bad)))
        with self.assertRaises(ValueError):
            list(ia.read_base(io.BytesIO(packed[:-1]),len(packed)))
        buf=io.BytesIO()
        with zipfile.ZipFile(buf,"w") as z:
            z.writestr("AssetData/test",packed)
        with zipfile.ZipFile(buf) as z:
            dest=self.folder/"local.img"
            ia.stage(z,"test",dest,True)
            self.assertEqual(dest.read_bytes(),plain)
            dest.write_bytes(b"preserve")
            with self.assertRaisesRegex(ValueError, "conflicting"):
                ia.stage(z,"test",dest,True)
            self.assertEqual(dest.read_bytes(),b"preserve")
        self.assertEqual(list(self.folder.iterdir()),[dest])

    def test_no_wrong_gpt(self):
        file=self.folder/"test.raw"
        testdisk.create(file)
        with self.assertRaisesRegex(ValueError,"APFS"):
            recovery.validate(file)
        with file.open("r+b") as f:
            f.seek(512+16)
            b=f.read(1)
            f.seek(-1,1)
            f.write(bytes([b[0]^1]))
        with self.assertRaisesRegex(ValueError,"CRC"):
            recovery.validate(file)
        with self.assertRaises(FileExistsError):
            testdisk.create(file)


if __name__=="__main__":
    unittest.main()
