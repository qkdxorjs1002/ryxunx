# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the ACPI fixture and verify that stale displays are rejected."""
from pathlib import Path
import os
import stat
import struct
import tempfile
import unittest

from vm.battery import telemetry, SIZE
from vm.observe import console_pixels


@unittest.skipUnless(os.name == "posix", "POSIX register mapping and permissions")
class BatteryRegisters(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory(prefix="qemu.")
        self.addCleanup(scratch.cleanup)
        self.folder = Path(scratch.name).resolve()
        self.path = self.folder / "battery.bin"
        self.addCleanup(os.umask, os.umask(0o077))

    def test_updates_reach_the_existing_mapping(self):
        import mmap
        telemetry(self.folder, create=True)
        self.assertEqual(self.path.stat().st_size, SIZE)
        self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o600)
        with self.path.open("rb") as f, mmap.mmap(f.fileno(), SIZE, access=mmap.ACCESS_READ) as m:
            initial = (0, 1, 7200, 36000, 11400)
            self.assertEqual(struct.unpack_from("<5I", m), initial)
            telemetry(self.folder, charge=True)
            self.assertEqual(struct.unpack_from("<5I", m), (1, 2, 12400, 36480, 11850))
            with self.assertRaises(FileExistsError):
                telemetry(self.folder, create=True)
            telemetry(self.folder)
            self.assertEqual(struct.unpack_from("<5I", m), initial)
            self.assertEqual(m[20:64], bytes(44))

    def test_reject_alias_and_unexpected_size(self):
        other = self.folder / "other"
        other.write_bytes(b"private")
        self.path.symlink_to(other)
        with self.assertRaises(OSError):
            telemetry(self.folder, charge=True)
        self.path.unlink()
        os.link(other, self.path)
        with self.assertRaises(ValueError):
            telemetry(self.folder, charge=True)
        self.path.unlink()
        other.rename(self.path)
        with self.assertRaises(ValueError):
            telemetry(self.folder, charge=True)
        self.assertEqual(self.path.read_bytes(), b"private")

    def test_reject_public_scratch_and_registers(self):
        self.folder.chmod(0o755)
        with self.assertRaises(ValueError):
            telemetry(self.folder, create=True)
        self.folder.chmod(0o700)
        telemetry(self.folder, create=True)
        self.path.chmod(0o644)
        with self.assertRaises(ValueError):
            telemetry(self.folder, charge=True)


class ConsoleTelemetry(unittest.TestCase):
    def test_stale_battery_is_visible(self):
        # Use a sparse font with a single dot on '5'. The other '5' on
        # screen is the last digit of the Darwin major version.
        font = bytearray(4096)
        font[ord("5") * 16] = 1
        screen = bytearray(2560 * 1600 * 3)
        for y, index, scale, color in ((276, 8, 4, 0xe6f1ff), (764, 19, 3, 0x9bb3c9)):
            for row in range(y, y + scale):
                x = 160 + index * 8 * scale
                pos = (row * 2560 + x) * 3
                screen[pos:pos+3*scale] = color.to_bytes(3, "big") * scale
        self.assertTrue(console_pixels(screen, False, font, 0, 24, False))
        self.assertFalse(console_pixels(screen, False, font, 0, 24, True))
        self.assertFalse(console_pixels(screen, True, font, 0, 24, False))
        self.assertFalse(console_pixels(screen, False, font, 0, 24, False, mirror=True))
