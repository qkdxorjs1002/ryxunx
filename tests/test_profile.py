# SPDX-License-Identifier: GPL-2.0-only
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import collect


class TestProfile(unittest.TestCase):
    def test_physical_profile_and_collection_keys(self):
        p=json.loads((ROOT/"profiles/g1628-04.json").read_text(encoding="utf8"))
        self.assertEqual(p["system"]["model"],collect.MODEL)
        self.assertEqual(p["system"]["threads"],2*p["system"]["cores"])
        self.assertEqual(set(p["pci"]),set(collect.PCI))
        self.assertEqual(set(p["usb"]),set(collect.USB))
        self.assertIn("NVTK0603",p["acpi"])
        self.assertLessEqual(set(p["pci"].values())|set(p["usb"].values()),collect.DRIVERS)
        panel=p["panel"]
        self.assertEqual(panel["desktop"],panel["native"][::-1])
        measured=[1000*t["clock_khz"]/t["htotal"]/t["vtotal"] for t in panel["displayid_timings"]]
        self.assertEqual([round(hz) for hz in measured],[panel["refresh_hz"]]+panel["other_hz"])
        self.assertEqual(panel["desktop"],[2560,1600])
        self.assertEqual(panel["refresh_hz"],144)


if __name__=="__main__":
    unittest.main()
