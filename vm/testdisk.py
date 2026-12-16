#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Create a new sparse 64 MiB GPT test file with one empty data partition."""
import struct
import sys
import uuid
import zlib

SECTORS = 131072
BLOCK = 512


def create(path):
    table = bytearray(128 * 128)
    struct.pack_into("<16s16sQQQ", table, 0,
                     uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4").bytes_le,
                     uuid.uuid4().bytes_le, 2048, SECTORS - 2049, 0)
    disk_id = uuid.uuid4().bytes_le
    mbr = bytearray(BLOCK)
    struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\0\2\0", 0xee, b"\xff"*3, 1, SECTORS-1)
    mbr[510:] = b"\x55\xaa"

    def header(lba, mirror, start):
        buf = bytearray(BLOCK)
        struct.pack_into("<8sIIIIQQQQ16sQIII", buf, 0, b"EFI PART", 65536, 92, 0, 0,
                         lba, mirror, 34, SECTORS-34, disk_id, start, 128, 128, zlib.crc32(table))
        struct.pack_into("<I", buf, 16, zlib.crc32(buf[:92]))
        return buf

    with open(path, "xb") as disk:
        disk.write(mbr)
        disk.write(header(1, SECTORS - 1, 2))
        disk.write(table)
        disk.seek((SECTORS-33)*BLOCK)
        disk.write(table)
        disk.write(header(SECTORS-1, 1, SECTORS-33))


if __name__ == "__main__":
    create(sys.argv[1])
