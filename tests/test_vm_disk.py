# SPDX-License-Identifier: APSL-2.0
from pathlib import Path
import os
import tempfile
import unittest
from unittest.mock import patch

from boot import private_vm as vm


@unittest.skipUnless(os.name == "posix", "POSIX storage permissions")
class PrivateDisk(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.base = Path(d.name).resolve()
        self.template = self.base/"template.fd"
        self.template.write_bytes(b"firmware")
        self.target = self.base/"private"
        self.addCleanup(os.umask, os.umask(0o077))
        size = patch.object(vm, "SIZE", 65536)
        size.start()
        self.addCleanup(size.stop)

    def test_restart_does_not_reformat(self):
        identity = vm.prepare(self.target, self.template)
        disk = self.target/"target.raw"
        with disk.open("r+b") as f:
            f.write(b"guest data")
        (self.target/"vars.fd").write_bytes(b"modified")
        self.assertEqual(identity, vm.prepare(self.target, self.template))
        self.assertTrue(disk.read_bytes().startswith(b"guest data"))
        self.assertEqual((self.target/"vars.fd").read_bytes(), b"modified")

    def test_partial_target_is_never_adopted(self):
        self.target.mkdir()
        data = self.target/"target.raw"
        data.write_bytes(b"keep")
        with self.assertRaises((OSError, ValueError)):
            vm.prepare(self.target, self.template)
        self.assertEqual(data.read_bytes(), b"keep")

    def test_reject_links_and_changed_permissions(self):
        vm.prepare(self.target, self.template)
        disk = self.target/"target.raw"
        other = self.base/"other"
        os.link(disk, other)
        with self.assertRaises(ValueError):
            vm.prepare(self.target, self.template)
        disk.unlink()
        disk.symlink_to(other)
        with self.assertRaises(ValueError):
            vm.prepare(self.target, self.template)
        disk.unlink()
        other.rename(disk)
        disk.chmod(0o644)
        with self.assertRaises(ValueError):
            vm.prepare(self.target, self.template)
