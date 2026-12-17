# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import hashlib
import plistlib
import shutil
import subprocess
import tempfile
import unittest

from hosted import probe_build


class RecoveryProbeTest(unittest.TestCase):
    def test_imports_and_usage(self):
        with tempfile.TemporaryDirectory() as root:
            paths = probe_build.imports(Path(root))
            self.assertEqual(len(paths), len(probe_build.INTERFACES))
            for item, path in zip(probe_build.INTERFACES, paths):
                data = path.read_text(encoding="ascii")
                self.assertIn(f"install-name: '{item}'", data)
                self.assertIn("x86_64-macos", data)
                self.assertTrue(item.startswith(("/usr/lib/", "/System/Library/Frameworks/")))
        info = plistlib.loads((probe_build.SOURCE / "probe.plist").read_bytes())
        self.assertEqual(info["CFBundleExecutable"], "rxprobe")
        self.assertTrue(info["NSBluetoothAlwaysUsageDescription"])

    @unittest.skipUnless(all(shutil.which(x) for x in (
        "ld64.lld-19", "clang-19", "llvm-otool-19", "llvm-nm-19"
    )), "needs LLVM 19 from the Debian lab")
    def test_guest_linkage(self):
        with tempfile.TemporaryDirectory() as root:
            out = Path(root) / "files"
            digest = probe_build.build(out)
            app = out / "rxprobe"
            self.assertEqual(list(out.iterdir()), [app])
            self.assertEqual(hashlib.sha256(app.read_bytes()).hexdigest(), digest)
            with self.assertRaises(FileExistsError):
                probe_build.build(out)
            self.assertEqual(hashlib.sha256(app.read_bytes()).hexdigest(), digest)
            used = subprocess.check_output(["llvm-nm-19", "-uj", app], text=True)
            allowed = set().union(*probe_build.INTERFACES.values())
            self.assertLessEqual(set(used.splitlines()), allowed)
            linked = subprocess.check_output(["llvm-otool-19", "-L", app], text=True)
            self.assertEqual({s.split()[0] for s in linked.splitlines()[1:]},
                             set(probe_build.INTERFACES))
            commands = subprocess.check_output(["llvm-otool-19", "-l", app], text=True)
            self.assertIn("LC_CODE_SIGNATURE", commands)
            self.assertIn("sectname __info_plist", commands)
            self.assertNotIn("LC_RPATH", commands)
