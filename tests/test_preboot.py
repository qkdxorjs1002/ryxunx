# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import io
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import uuid
import zipfile
import zlib

from tools import unseal
if sys.platform == "linux":
    import fcntl
    from boot import preboot


class ArchiveTest(unittest.TestCase):
    @staticmethod
    def archive(entries):
        f = io.BytesIO()
        with zipfile.ZipFile(f, "w") as z:
            for name, val in entries.items():
                z.writestr(name, val)
        f.seek(0)
        return f

    def test_ciphertext_only(self):
        data = b"age-encryption.org/v1\n-> X25519 example\n"
        valid = {"ryxunx-xnu.age": data}
        self.assertEqual(unseal.encrypted(self.archive(valid)), data)
        for entries in [{"../ryxunx-xnu.age": data}, {**valid, "kernel": b""},
                        {"ryxunx-xnu.age": b"plaintext"}]:
            with self.assertRaises(ValueError):
                unseal.encrypted(self.archive(entries))

    def test_kernel_identity(self):
        sample = bytearray(struct.pack("<8I", 0xfeedfacf, 0x1000007, 3, 2, 1, 8, 0, 0) +
                           b"12345678Darwin Kernel Version 25.5.0/DEVELOPMENT_X86_64")
        digest = hashlib.sha256(sample).hexdigest()
        unseal.validate(sample, digest)
        with self.assertRaises(ValueError):
            unseal.validate(sample, "0"*64)
        for offset in (0, 4, 12, 16, 20):
            other = sample.copy()
            struct.pack_into("<I", other, offset, 0xffffffff)
            with self.assertRaises(ValueError):
                unseal.validate(other, hashlib.sha256(other).hexdigest())


@unittest.skipUnless(sys.platform == "linux", "Linux APFS file locking")
class TestGPT(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name).resolve()
        self.image = self.dir/"disk.raw"
        self.size = 8192
        self.table = bytearray(16384)
        self.table[:16] = preboot.APFS.bytes_le
        self.table[16:32] = uuid.uuid4().bytes_le
        struct.pack_into("<2Q", self.table, 32, 2048, 6143)
        self.rebuild()

    def rebuild(self):
        with self.image.open("wb") as f:
            f.truncate(self.size * 512)
            for lba, array in ((1, 2), (self.size-1, self.size-33)):
                h = bytearray(512)
                h[:8] = b"EFI PART"
                struct.pack_into("<2I", h, 8, 65536, 92)
                struct.pack_into("<4Q", h, 24, lba, self.size-lba, 34, self.size-34)
                struct.pack_into("<Q3I", h, 72, array, 128, 128, zlib.crc32(self.table))
                struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
                f.seek(512*lba)
                f.write(h)
                f.seek(512*array)
                f.write(self.table)
            f.seek(512*2048+32)
            f.write(struct.pack("<4sIQ", b"NXSB", 4096, 512))

    def test_window(self):
        with preboot.offline(self.image) as fd:
            p, = preboot.containers(fd)
            self.assertEqual(p.seek(32), 32)
            self.assertEqual(p.read(4), b"NXSB")
            self.assertEqual(p.seek(-3, 2), p.length-3)
            self.assertEqual(len(p.read(100)), 3)
            for delta in (-p.length-1, 1):
                with self.assertRaises(ValueError):
                    p.seek(delta, 2)

    def test_bounds_and_crc(self):
        for offset in [512, 1024, 512*(self.size-33), 512*(self.size-1),
                       512*2048+32, 512*2048+41]:
            with self.subTest(offset=offset):
                self.rebuild()
                with self.image.open("r+b") as f:
                    f.seek(offset)
                    f.write(b"\xff")
                with preboot.offline(self.image) as fd, self.assertRaises(ValueError):
                    preboot.containers(fd)
        self.table[128:256] = self.table[:128]
        self.rebuild()
        with preboot.offline(self.image) as fd, self.assertRaises(ValueError):
            preboot.containers(fd)

    def test_live_target_and_links(self):
        link = self.dir/"link"
        link.symlink_to(self.image)
        with self.assertRaises(ValueError), preboot.offline(link):
            self.fail("symlink accepted")
        target = self.dir/"target.raw"
        self.image.rename(target)
        with (self.dir/"vmid").open("wb") as held:
            fcntl.flock(held, fcntl.LOCK_EX)
            with self.assertRaises(BlockingIOError), preboot.offline(target):
                self.fail("opened active VM")


if __name__ == "__main__":
    unittest.main()
