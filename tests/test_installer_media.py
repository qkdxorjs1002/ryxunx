# SPDX-License-Identifier: GPL-2.0-only
"""No Apple files required. Exercise the HFS+ view that Recovery mounts."""
import hashlib
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"tools"))
from installer_media import payload, support_extent, validate_image
from tahoe import BLOCK, HEADER


def disk(length):
    """One APM partition, two catalog nodes and a contiguous HFS+ file."""
    start = 2048
    total = 8 + (length+2047)//2048
    image = bytearray(32768)
    struct.pack_into(">2sH", image, 0, b"ER", 512)
    struct.pack_into(">2sHIII", image, 512, b"PM", 0, 1, 4, total*4)
    image[560:569] = b"Apple_HFS"
    image[start+1024:start+1028] = b"H+\0\4"
    struct.pack_into(">II", image, start+1064, 2048, total)
    struct.pack_into(">Q4I", image, start+1024+272, 8192, 0, 4, 1, 4)
    catalog = start + 2048
    struct.pack_into(">H", image, catalog+32, 4096)
    leaf = catalog + 4096
    struct.pack_into(">BBH", image, leaf+8, 255, 1, 1)
    key = "SharedSupport.dmg".encode("utf-16be")
    off = 14
    struct.pack_into(">HIH", image, leaf+off, len(key)+6, 20, len(key)//2)
    data = leaf+off+8+len(key)
    image[data-len(key):data] = key
    struct.pack_into(">H", image, data, 2)
    struct.pack_into(">HH", image, leaf+4092, data+248-leaf, off)
    struct.pack_into(">Q4I", image, data+88, length, 0, total-8, 8, total-8)
    return image, start+2048*total, start+8*2048


class InstallerVolume(unittest.TestCase):
    def test_hfs_reads_64_bit_fork_without_copying_gigabytes(self):
        size = (17 << 30) + 237
        image, end, location = disk(size)
        self.assertEqual(support_extent(io.BytesIO(image), end), (location, size))
        with self.assertRaises(ValueError):
            support_extent(io.BytesIO(image), end-1)
        for offset in (0, 512, 560, 3072, 4096+32, 8192+4095):
            broken = image.copy()
            broken[offset] ^= 0xff
            with self.subTest(field=offset), self.assertRaises(ValueError):
                support_extent(io.BytesIO(broken), end)

    def test_corrupt_or_short_embedded_package(self):
        content = b"local-package" * 9
        image, _, offset = disk(len(content))
        image[offset:offset+len(content)] = content
        record = BLOCK.pack(len(content), hashlib.sha256(content).digest())
        table = HEADER.pack(b"CNKL",HEADER.size,1,1,2,0,1,HEADER.size,HEADER.size+len(record)) + record
        data = table + hashlib.sha256(table).digest()
        with tempfile.TemporaryDirectory() as d:
            path = Path(d)/"installer.iso"
            path.write_bytes(image)
            validate_image(path, {"Size":len(content)}, data)
            with self.assertRaises(ValueError):
                validate_image(path, {"Size":len(content)+1}, data)
            image[offset+1] ^= 7
            path.write_bytes(image)
            with self.assertRaises(ValueError):
                validate_image(path, {"Size":len(content)}, data)

    def test_xar_payload_identity(self):
        data = b"pbzx anonymous test"
        digest = hashlib.sha256(data).hexdigest()
        entry = (f'<file><name>Payload</name><data><offset>20</offset><length>{len(data)}</length>'
                 f'<size>{len(data)}</size><encoding style="application/octet-stream"/>'
                 f'<archived-checksum style="sha256">{digest}</archived-checksum></data></file>')
        def xar(files):
            xml = f"<xar><toc>{files}</toc></xar>".encode("ascii")
            toc = zlib.compress(xml)
            return (struct.pack(">4sHHQQI",b"xar!",28,1,len(toc),len(xml),1) +
                    toc + hashlib.sha1(toc).digest() + data)
        archive = xar(entry)
        self.assertEqual(payload(io.BytesIO(archive)), data)
        for bad in (archive[:-1],archive[:-1]+b"?",xar(entry+entry),xar(""),b"!!"+archive[2:]):
            with self.assertRaises(ValueError):
                payload(io.BytesIO(bad))


if __name__ == "__main__":
    unittest.main()
