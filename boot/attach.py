#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Hot-plug one verified, read-only installer into the private recovery VM."""
from pathlib import Path
import os
import stat
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT/"tools"))
from installer_media import inputs, validate_image  # noqa: E402
from tahoe import require  # noqa: E402
from vm.observe import Monitor  # noqa: E402

NAME = "ryxunx | Intel Tahoe recovery | intel-kvm | ovmf"
NODES = ("installer-host", "installer-ro")


def verify_guest(q, lab):
    require(q.run("query-name").get("name") == NAME, "unexpected guest")
    require(q.run("query-status")["running"], "resume the recovery window first")
    drives = {b["device"]:b["inserted"] for b in q.run("query-block")
              if b.get("device") and "inserted" in b}
    target = drives.get("target", {})
    require(target.get("file") == str(lab/"tahoe-vm"/"target.raw")
            and target.get("drv") == "raw" and target.get("ro") is False,
            "wrong installer target")
    require("base" in drives and "esp" in drives and drives["esp"]["ro"], "not the recovery VM")


def installed(q, image):
    nodes = {b["node-name"]:b for b in q.run("query-named-block-nodes")}
    if not any(name in nodes for name in NODES):
        return False
    require(all(k in nodes and nodes[k]["ro"] is True for k in NODES),
            "conflicting installer nodes")
    require(nodes[NODES[0]].get("drv") == "file" and nodes[NODES[1]].get("drv") == "raw" and
            all(Path(nodes[k]["file"]).samefile(image) for k in NODES),
            "unexpected existing media")
    drives = [b for b in q.run("query-block")
              if b.get("inserted",{}).get("node-name") == NODES[1]]
    require(len(drives) == 1 and "rx-installer" in drives[0].get("qdev","") and
            drives[0]["inserted"]["ro"], "installer drive not attached read-only")
    return True


def attach(q, image):
    if installed(q, image):
        return False
    made = []
    try:
        q.run("blockdev-add", **{"driver":"file", "filename":str(image),
                                 "node-name":NODES[0], "read-only":True})
        made.append(NODES[0])
        q.run("blockdev-add", **{"driver":"raw", "file":NODES[0],
                                 "node-name":NODES[1], "read-only":True})
        made.append(NODES[1])
        q.run("device_add", driver="usb-storage", id="rx-installer", bus="xhci.0",
              drive=NODES[1], removable=True, serial="ryxunx-installer")
    except RuntimeError:
        for name in reversed(made):
            q.run("blockdev-del", **{"node-name":name})
        raise
    require(installed(q, image), "cannot verify installer")
    return True


def main():
    lab = Path(os.environ["OUT"])
    image = lab/"installer.iso"
    require(os.getuid() != 0 and image.is_absolute() and image.resolve() == image and
            not image.is_relative_to(ROOT), "use the private WSL lab")
    st = image.lstat()
    require(stat.S_ISREG(st.st_mode) and st.st_uid == os.getuid() and
            stat.S_IMODE(st.st_mode) == 0o400, "expected a read-only lab image")
    sessions = []
    for folder in (lab/"boot").glob("vm.*"):
        sock = folder/"monitor"
        if (not sock.is_socket() or sock.resolve() != sock or
                folder.stat().st_uid != os.getuid() or folder.stat().st_mode & 0o077 or
                sock.stat().st_uid != os.getuid()):
            continue
        sessions.append(folder)
    require(len(sessions) == 1, "need exactly one visible recovery session")
    _, pkg, integrity = inputs((ROOT.parent/"local-media").resolve())
    validate_image(image, pkg, integrity)
    require(os.path.samestat(st,image.lstat()) and image.stat().st_mtime_ns == st.st_mtime_ns,
            "installer changed during verification")
    monitor = Monitor(sessions[0])
    verify_guest(monitor,lab)
    fresh = attach(monitor,image)
    print("RX PASS read-only Tahoe USB " + ("attached" if fresh else "already attached"))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError) as exc:
        raise SystemExit(f"Installer attachment failed ({exc})")
