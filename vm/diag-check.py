# SPDX-License-Identifier: GPL-2.0-only
"""Verify the actual guest archive in the same boot without exporting it."""
import json
import os
from pathlib import Path
import sys
import zipfile

path = Path(sys.argv[1])
with zipfile.ZipFile(path) as archive:
    assert path.stat().st_mode & 0o777 == 0o600
    assert set(archive.namelist()) == {"report.json","summary.txt"} and archive.testzip() is None
    data = json.loads(archive.read("report.json"))
host = data["system"]
assert host["environment"]=="linux-test-vm", "expected the QEMU lab"
assert host["logical_cpus"]==host["fki"]["visited_cpus"]
assert "fki" in host["modules"] and "rx_machine_test" in host["modules"]
assert any(n["kind"]=="fki" for n in host["net"])
assert any(s["kind"]=="Battery" and s["capacity"]==75 for s in host["power"]["supplies"])
assert any(s["state"]=="connected" for s in host["screens"])
assert any(r["source"]=="dmesg-current" and r["status"]=="ok" for r in data["evidence"])
print("RX PASS diagnostics zip=2 mode=0600 cpu=%d battery=75 drm=connected net=fki" % os.cpu_count())
