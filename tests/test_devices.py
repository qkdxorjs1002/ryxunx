# SPDX-License-Identifier: GPL-2.0-only
import json
from pathlib import Path
import tempfile
import unittest

from tools import devices


class DeviceTests(unittest.TestCase):
    def setUp(self):
        self.profile = json.loads(devices.PROFILE.read_text())

    def test_profile_matches_observed_bus_classes(self):
        rows = list(devices.queries(self.profile))
        self.assertEqual(len(rows),16)
        self.assertEqual(len({x[2] for x in rows}.union(devices.ADDITIONAL)),19)
        self.assertIn(("NVTK0603","acpi:NVTK0603:PNP0C50:","i2c_hid_acpi"), rows)
        self.assertEqual({dev for dev,query,name in rows if name=="xhci_pci"},
                         {"1022:151a","1022:151b","1022:151e","1022:151f"})
        self.assertTrue(any(query.endswith("bc03sc80i00") for _,query,_ in rows))
        self.assertEqual(sum(name=="usbhid" for _,_,name in rows),2)

    def test_class_and_acpi_fallbacks(self):
        self.profile["pci"] = {"1002:150e":"amdgpu","8086:2725":"iwlwifi"}
        self.profile["usb"] = {"8087:0032":"btusb"}
        self.profile["acpi"] = {"NVTK0603":"i2c_hid_acpi"}
        aliases = """alias pci:v00001002d*sv*sd*bc03sc80i00* amdgpu
alias pci:v00008086d00002725sv*sd*bc*sc*i* iwlwifi
alias usb:v*p*d*dc*dsc*dp*icE0isc01ip01in* btusb
alias acpi*:PNP0C50:* i2c_hid_acpi
"""
        self.assertEqual(devices.resolve(self.profile,aliases),
                         ["amdgpu","iwlwifi","btusb","i2c_hid_acpi"])
        for original, replacement in (("PNP0C50","ACPI0C50"),("sc80","sc00"),
                                      ("sv*","sv00000000"),("ip01","ip04"),
                                      ("iwlwifi","wrong_driver")):
            with self.subTest(original=original), self.assertRaises(ValueError):
                devices.resolve(self.profile,aliases.replace(original,replacement))
        self.profile["pci_class"]["1002:150e"]="03**00"
        with self.assertRaises(ValueError):
            devices.resolve(self.profile,aliases)

    def test_private_firmware_copies(self):
        with tempfile.TemporaryDirectory() as name:
            parent = Path(name)
            root = parent/"payload"
            src = root/"usr/lib/firmware"
            stage = parent/"stage"
            files = (*devices.REQUIRED,"iwlwifi-ty-a0-gf-a0-89.ucode")
            for path in files:
                dest = src/path
                dest.parent.mkdir(parents=True,exist_ok=True)
                dest.write_bytes(b"F")
            self.assertEqual(devices.firmware(root,stage),len(files))
            records = (stage/"driver-checksums").read_text()
            self.assertEqual(len(records.splitlines()),len(files))
            self.assertNotIn(name,records)
            with self.assertRaises(FileExistsError):
                devices.firmware(root,stage)
            (src/files[-1]).unlink()
            with self.assertRaisesRegex(ValueError,"AX210"):
                devices.firmware(root,parent/"missing")
            try:
                (src/files[-1]).symlink_to(stage/"driver-checksums")
            except OSError:
                return  # Windows can require extra permission for symlinks
            with self.assertRaisesRegex(ValueError,"file or link"):
                devices.firmware(root,parent/"escape")


if __name__=="__main__":
    unittest.main()
