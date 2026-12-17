# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
from unittest.mock import patch
import argparse
import contextlib
import io
import plistlib
import struct
import subprocess
import sys
import tempfile
import unittest

from mac import kdk


def macho(kind=2, arch=0x1000007, count=0, size=0):
    return struct.pack("<8I", 0xfeedfacf, arch, 3, kind, count, size, 0, 0)


def collection(entries):
    vectors = []
    start = 4096
    for i, key in enumerate(entries):
        data = (key.encode() + b"\0")
        data = data.ljust((len(data)+7)&~7, b"\0")
        vectors.append(struct.pack("<IIQQII", 0x80000035, 32+len(data),
                                   0x100000+i*4096, start+i*32, 32, 0)+data)
    commands = b"".join(vectors)
    return (macho(12, count=len(entries), size=len(commands))+commands).ljust(start,b"\0") + \
        macho()*len(entries)


class KDKTests(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.tmp = Path(d.name).resolve()
        self.kit = self.tmp/"KDK_26.5_25F100.kdk"
        self.reference = self.kit/"System/Library/Kernels/kernel.development"
        self.reference.parent.mkdir(parents=True)
        self.data = macho()+b"Darwin Kernel Version 25.5.0: DATE; root:xnu-12377.121.6~1/DEVELOPMENT_X86_64"
        self.reference.write_bytes(self.data)

    def test_kit_source_and_cpu(self):
        self.assertEqual(kdk.choose(None, self.tmp),(self.kit,"25F100"))
        self.assertEqual(kdk.kit_kernel(self.kit),self.reference)
        for bad in (self.data.replace(b"121.6",b"161.15"), self.data.replace(b"25.5",b"25.6"),
                    macho(arch=0x100000c)+self.data[32:]):
            with self.subTest(bad=bad[:12]), self.assertRaises(ValueError):
                self.reference.write_bytes(bad)
                kdk.kit_kernel(self.kit)

    def test_prefer_release_kit(self):
        preferred = self.tmp/"KDK_26.5_25F71.kdk"
        (preferred/"System/Library").mkdir(parents=True)
        self.assertEqual(kdk.choose(None, self.tmp), (preferred, "25F71"))
        self.assertEqual(kdk.choose(self.kit, self.tmp), (self.kit, "25F100"))

    def test_25f71_development_banner_and_split_headers(self):
        self.reference.write_bytes(self.data.replace(b"xnu-",b"xnu_development-"))
        self.assertEqual(kdk.kit_kernel(self.kit),self.reference)
        kdk.development_kernel(self.reference)
        self.reference.write_bytes(self.reference.read_bytes().replace(b"121.6",b"121.60"))
        with self.assertRaises(ValueError):
            kdk.kit_kernel(self.kit)
        with self.assertRaises(ValueError):
            kdk.development_kernel(self.reference)
        lib=self.kit/"System/Library"
        private=lib/"Frameworks/Kernel.framework/Versions/A/PrivateHeaders/platform"
        for path in ("CoreEntitlements/V2/API.h","TrustCache/API.h","CodeSignature/Entitlements.h"):
            (private/path).parent.mkdir(parents=True)
            (private/path).write_text("header")
        found=kdk.headers(self.kit)
        self.assertEqual(found,{"TrustCache":private/"TrustCache","CodeSignature":private/"CodeSignature"})
        support=lib/"KernelSupport/CoreEntitlements/V2"
        support.mkdir(parents=True)
        (support/"Kernel.h").write_text("implementation")
        self.assertEqual(kdk.headers(self.kit)["CoreEntitlements/V2"],private/"CoreEntitlements/V2")

    def test_explicit_sdk_cross_target(self):
        sdk=self.tmp/"SDK"
        framework=sdk/"System/Library/Frameworks/Kernel.framework"
        framework.mkdir(parents=True)
        def compiler(argv,**kwargs):
            self.assertEqual(argv[argv.index("-arch")+1],"x86_64")
            self.assertEqual(argv[argv.index("-isysroot")+1],str(sdk))
            Path(argv[argv.index("-o")+1]).write_bytes(macho(kind=1))
        with patch.dict(kdk.os.environ,{"RX_SDKROOT":str(sdk)}), \
                patch.object(kdk.subprocess,"run",side_effect=compiler) as cc:
            for value in (27,"27.0","26.","26.5-old",""):
                (sdk/"SDKSettings.plist").write_bytes(plistlib.dumps({"Version":value}))
                with self.subTest(value=value),self.assertRaises(ValueError):
                    kdk.check_compiler()
            cc.assert_not_called()
            (sdk/"SDKSettings.plist").write_bytes(plistlib.dumps({"Version":"26.5"}))
            kdk.check_compiler()
            framework.rmdir()
            with self.assertRaises(ValueError):
                kdk.check_compiler()
            cc.assert_called_once()

    def test_check_host_does_not_probe_boot_volume(self):
        args = argparse.Namespace(action="check-host", kdk=self.kit, headers=None,
                                  volume=self.tmp/"no-target-volume", kernel=None)
        with contextlib.redirect_stdout(io.StringIO()), \
                patch.object(kdk.sys, "platform", "darwin"), \
                patch.object(kdk.os, "geteuid", return_value=501, create=True), \
                patch.dict(kdk.os.environ, {"GITHUB_ACTIONS":"false"}), \
                patch.object(kdk, "check_compiler") as cc, \
                patch.object(kdk.shutil, "which", return_value="/bin/tool"), \
                patch.object(kdk, "check_volume") as check_volume:
            self.assertEqual(kdk.run(args), 0)
            check_volume.assert_not_called()
            cc.assert_called_once()
            args.action = "check"
            check_volume.side_effect = ValueError("wrong target")
            self.assertEqual(kdk.run(args), 2)
            check_volume.assert_called_once_with(args.volume, "25F100")

    def test_reject_wrong_cross_target(self):
        def compile_object(argv, **kwargs):
            self.assertEqual(argv[argv.index("-arch")+1], "x86_64")
            Path(argv[argv.index("-o")+1]).write_bytes(macho(kind=1, arch=0x100000c))
        with patch.object(kdk.subprocess, "check_output", return_value="26.5"), \
                patch.object(kdk.subprocess, "run", side_effect=compile_object):
            with self.assertRaisesRegex(ValueError, "x86_64"):
                kdk.check_compiler()

    @unittest.skipUnless(sys.platform=="darwin", "Requires Xcode")
    def test_cross_compiler(self):
        kdk.check_compiler()

    def test_fat_arch_ranges(self):
        fat = struct.pack(">7I", 0xcafebabe, 1, 0x1000007, 3, 32, len(self.data), 0)+b"\0"*4
        self.assertEqual(kdk.intel_slice(fat+self.data),self.data)
        with self.assertRaises(ValueError):
            kdk.intel_slice(fat+self.data[:-1])

    def test_separate_development_and_diskless_profiles(self):
        renamed = self.tmp/"my-local-kernel"
        renamed.write_bytes(self.data)
        kdk.development_kernel(renamed)
        for marker in (b"ryxunx-diskless-only", b"_rx_provider_ready"):
            renamed.write_bytes(self.data + b"\0" + marker)
            with self.subTest(marker=marker), self.assertRaisesRegex(ValueError,"diskless"):
                kdk.development_kernel(renamed)
        for bad in (self.data.replace(b"121.6",b"121.8"), self.data.replace(b"25.5",b"25.6"),
                    self.data.replace(b"DEVELOPMENT",b"RELEASE"), collection(kdk.NEEDED)):
            renamed.write_bytes(bad)
            with self.assertRaises(ValueError):
                kdk.development_kernel(renamed)
        check = self.tmp/"kernel.compile-check.copy"
        check.write_bytes(self.data)
        with self.assertRaisesRegex(ValueError,"Compile-check"):
            kdk.development_kernel(check)

    def test_volume_match(self):
        info = self.tmp/"System/Library/CoreServices/SystemVersion.plist"
        info.parent.mkdir(parents=True)
        (self.tmp/"System/Library/Extensions").mkdir()
        info.write_bytes(plistlib.dumps({"ProductVersion":"26.5","ProductBuildVersion":"25F100"}))
        with self.assertRaisesRegex(ValueError, "launchd"):
            kdk.check_volume(self.tmp, "25F100")
        init = self.tmp/"sbin/launchd"
        init.parent.mkdir()
        for invalid in (macho(1), macho(arch=0x100000c)):
            init.write_bytes(invalid)
            with self.assertRaises(ValueError):
                kdk.check_volume(self.tmp, "25F100")
        init.write_bytes(macho())
        with self.assertRaisesRegex(ValueError, "KDK"):
            kdk.check_volume(self.kit, "25F100")
        kdk.check_volume(self.tmp, "25F100")
        with self.assertRaises(ValueError):
            kdk.check_volume(self.tmp, "25G429")

    def test_headers_are_resolved_by_group(self):
        base = self.tmp/"extra"
        (base/"TrustCache").mkdir(parents=True)
        (base/"TrustCache/API.h").touch()
        self.assertEqual(kdk.headers(self.kit,base), {"TrustCache":base/"TrustCache"})

    def test_fileset_payloads(self):
        p = self.tmp/"temp.kc"
        valid = collection(kdk.NEEDED)
        p.write_bytes(valid)
        self.assertEqual(kdk.collection_ids(p),set(kdk.NEEDED))
        for bad in (valid[:-1], collection(("duplicate","duplicate")), valid[:12],
                    valid.replace(b"\xcf\xfa\xed\xfe", bytes(4))):
            p.write_bytes(bad)
            with self.assertRaises(ValueError):
                kdk.collection_ids(p)

    def test_collection_is_local_only(self):
        cmd = kdk.command(self.kit,self.tmp/"System Root",self.reference,self.tmp/"out")
        self.assertEqual(cmd[:2],["/usr/bin/kmutil","create"])
        self.assertEqual(cmd[cmd.index("--volume-root")+1],str(self.tmp/"System Root"))
        self.assertIn("--authentication",cmd)
        self.assertNotIn("--no-authorization",cmd)
        self.assertNotIn("--allow-missing-kdk",cmd)
        for option in ("--boot-path","--system-path"):
            self.assertEqual(Path(cmd[cmd.index(option)+1]).parent,self.tmp/"out")

    @unittest.skipUnless(sys.platform=="darwin","Check actual installed kmutil on Mac")
    def test_installed_kmutil_options(self):
        # Only ask the tool about its options. Never use the CI machine's
        # boot volume for a kernel build.
        cmd = kdk.command(self.kit,self.tmp/"root",self.reference,self.tmp/"out")
        help_text = subprocess.check_output(["/usr/bin/kmutil","create","--help"],
                                            text=True,stderr=subprocess.STDOUT)
        for arg in cmd:
            if arg.startswith("--"):
                self.assertIn(arg,help_text)


if __name__ == "__main__":
    unittest.main()
