# SPDX-License-Identifier: GPL-2.0-only
"""Inspect a measured local x86 host build before the VM may load it.

The kcgen container uses a flat payload and a relocation side table, not
Apple's on-disk BootKC format. Inputs are the operator's own builds. Hash
validation binds transport bytes, it is not a signing or boot trust policy.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import sys

from mac.kdk import development_kernel
from tools.unseal import validate

BASE = 0xffffff8000100000
CPU = 0x1000007
MAGIC = 0xfeedfacf
REQUIRED = {"com.apple.kernel", "com.apple.kec.corecrypto", "com.apple.security.AppleImage4",
            "com.apple.driver.AppleMobileFileIntegrity", "com.apple.security.sandbox",
            "com.apple.kec.pthread", "org.xnulinux.driver.XnuPlatform",
            "org.xnulinux.driver.XnuDisk", "com.apple.filesystems.apfs", "com.apple.iokit.IOStorageFamily"}


def check(value, reason):
    if not value:
        raise ValueError(reason)


def fileset(image):
    n = len(image)
    check(4096 <= n <= 256 << 20, "BootKC size outside VM limits")
    tag, size, span, reserved = struct.unpack_from("<8s3Q", image, n-32)
    check(tag == b"XNU86KC\0" and not reserved and size % 4096 == 0 and
          size >= 4096 and span >= 56 and size+span+32 == n, "invalid BootKC trailer")
    side, base, length, head, start, host, count = struct.unpack_from("<8s6Q", image, size)
    off = head-base
    check(side == b"XNU86KCS" and base == BASE and size == length and 0 < count <= 2000000 and
          56+4*count == span and 0 < off <= size-32 and off % 4096 == 0 and
          base <= start < head and base <= host <= head-8 and host % 8 == 0 and start != host,
          "invalid BootKC payload or entry points")
    mach, cpu, _, kind, commands, total, _, _ = struct.unpack_from("<8I", image, off)
    check((mach,cpu,kind) == (MAGIC,CPU,12) and 1 <= commands <= 2048 and
          8*commands <= total <= size-off-32, "missing Intel MH_FILESET")
    pos, end = off+32, off+32+total
    names = set()
    locations = set()
    for _ in range(commands):
        check(pos+8 <= end, "short fileset command")
        cmd, sz = struct.unpack_from("<II", image, pos)
        check(sz >= 8 and sz % 8 == 0 and pos+sz <= end, "invalid command length")
        if cmd == 0x80000035:
            check(sz >= 40, "short fileset entry")
            address, loc, label, res = struct.unpack_from("<QQII", image, pos+8)
            check(address == base+loc and loc % 4096 == 0 and loc+32 <= off and
                  loc not in locations and 32 <= label < sz and not res, "invalid member bounds")
            raw = image[pos+label:pos+sz]
            key, sep, padding = raw.partition(b"\0")
            check(sep and not padding.strip(b"\0") and re.fullmatch(rb"[a-zA-Z0-9_.-]{1,192}",key),
                  "invalid member identifier")
            name = key.decode("ascii")
            check(name not in names, "duplicate member")
            names.add(name)
            locations.add(loc)
            magic, arch, _, ftype = struct.unpack_from("<4I",image,loc)
            check((magic,arch,ftype) == (MAGIC,CPU,2 if name == "com.apple.kernel" else 11),
                  "incompatible fileset member")
        pos += sz
    check(pos == end and names >= REQUIRED, "missing boot dependencies")
    records = set()
    for (r,) in struct.iter_unpack("<I",memoryview(image)[size+56:n-32]):
        pos = r & 0x7fffffff
        check(pos <= size-8 and pos not in records, "invalid or duplicate relocation")
        records.add(pos)
    return names


def stage(mode, path, sha256, target, header):
    from hosted.reloc import generate
    check(path.is_absolute() and path.resolve() == path and re.fullmatch("[a-f0-9]{64}", sha256)
          and path.parent.name == sha256, "unexpected private input")
    st = path.lstat()
    check(stat.S_ISREG(st.st_mode) and st.st_uid == os.getuid() and st.st_nlink == 1 and
          stat.S_IMODE(st.st_mode) == 0o600 and 0 < st.st_size <= 256 << 20,
          "expected one private measured input")
    blob = path.read_bytes()
    check(hashlib.sha256(blob).hexdigest() == sha256, "private digest mismatch")
    if mode == "hosted-kernel":
        validate(blob, sha256)
        development_kernel(path, hosted=True)
        check(b"_xnulinux_host\0" in blob and b"_vstart\0" in blob, "no hosted entry")
        print("RX VERIFIED hosted kernel x86_64")
    else:
        names = fileset(blob)
        print("RX VERIFIED hosted BootKC x86_64 images=%d" % len(names))
    generate(blob, header)
    with target.open("xb") as f:
        f.write(blob)


EVENTS = (
    ("linux", r"^RX BOOT (?:hosted-kernel|hosted-kc|hosted-recovery|tahoe-hosted) AMD cpus=24"),
    ("fki", r"fki: x86_64 host, caps"),
    ("kc", r"xnu86: kernel collection: [1-9]"),
    ("vstart", r"xnu86: entering XNU cpu0 "),
    ("darwin", r"Darwin Kernel Version 25\.5\.0:"),
    ("platform", r"xnulinux: platform expert up"),
    ("pagetables", r"xnulinux: XNU's own page tables loaded"),
    ("i386", r"xnulinux: vstart done, on to i386_init"),
    ("iokit", r"XnuPlatform: hosted by Linux"),
    ("apfs", r"apfs_module_start:.*load:"),
    ("bsd", r"bsd_init:"),
    ("waiting", r"Waiting for boot volume|Still waiting for root device|IOKitWaitQuiet"),
    ("root", r"BSD root:"),
    ("root_trust", r"successfully validated on-disk root hash"),
    ("image4", r"successfully validated the payload and the manifest"),
    ("launchd", r"hello, launchd"),
    ("normal", r"startingInBaseSystem=NO startingInNormalOS=YES"),
    ("early_complete", r"Early boot complete\. Continuing system boot\."),
    ("wifi_radio", r"XnuWiFi: Linux's radio: [1-9]\d* channels,"),
    ("bluetooth_serial", r"XnuBluetooth: published serial port BLTH on channel 1"),
    ("ethernet_echo", r"^RX VERIFIED hosted Ethernet ICMP replies=3$"),
    ("gpu_wrangler", r"AppleGPUWrangler is up"),
    ("venus", r"XnuDrm: Venus capabilities verified calls=11 context=4"),
    ("mirror", r"^RX VERIFIED hosted mirror 1920x1080 samples=32400 "),
    ("lock_leak", r"RX LOCK unix=\d+ count=[1-9]"),
    ("dsmos_wait", r"Waiting for DSMOS\.\.\."),
    ("dsmos_registered", r"DSMOS has arrived"),
    ("windowserver", r"Successfully spawned WindowServer\["),
    ("panic", r"\bpanic\(cpu|Kernel panic|panic:"),
    ("fault", r"xnu86: XNU cpu\d+ faulted:"),
)


def report(mode, log):
    from tools.events import hosted_observations
    text = log.read_text(errors="replace")
    events = [key for key, regex in EVENTS if re.search(regex, text, re.M)]
    boot = hosted_observations(text,mode)
    check("chain" in boot,"unknown hosted boot mode")
    print("RX OBSERVED",mode,*events)
    print("RX CHAIN", boot["chain"], "pending", boot.get("failure") or "none")
    if boot.get("touch_sequence"):
        print("RX VERIFIED hosted direct multitouch via IOHID")
    if boot.get("power_sequence"):
        print("RX VERIFIED hosted battery and AC via IOPM")
    if boot.get("lan_echo"):
        print("RX VERIFIED hosted two-way Ethernet with ICMP echo")
    if boot.get("wifi_scan"):
        print("RX VERIFIED hosted Wi-Fi scan via IO80211")
    if boot.get("wifi_echo"):
        print("RX VERIFIED hosted WPA2 station with ICMP echo")
    if boot.get("wifi_rejoin"):
        print("RX VERIFIED hosted WPA2 reconnect with two separate ICMP exchanges")
    if boot.get("hci_advertising"):
        print("RX VERIFIED hosted LE advertising transport to FKI")
    if boot.get("att_peer"):
        print("RX VERIFIED virtual ATT peer replied, notified, disconnected")
    check(not ({"fault", "panic", "lock_leak"} & set(events)), "hosted kernel stopped on a fault")
    check(not boot.get("windowserver_crashes"), "WindowServer crashed after launch")
    check(boot["failure"] is None, "missing ordered boot stage: "+str(boot["failure"]))
    check({"linux","fki","vstart","darwin","i386"} <= set(events), "incomplete AMD handoff")
    if mode in ("hosted-kc","hosted-recovery","tahoe-hosted"):
        check({"kc","iokit","apfs","bsd"} <= set(events), "incomplete BootKC startup")
    if mode == "hosted-recovery":
        check(boot["overlay"] and
              "RX VERIFIED isolated BaseSystem geometry" in text and
              "RX VERIFIED recovery disk metadata unchanged" in text, "unverified recovery media")
        check({"root","launchd","windowserver"} <= set(events) and "normal" not in events,
              "recovery WindowServer startup incomplete")
        if boot.get("recovery_input"):
            print("RX PASS hosted recovery WindowServer, language panel, keyboard and pointer")
            for test in ("USB hotplug","absolute touch","touch selection"):
                verdict = "VERIFIED" if f"RX VERIFIED {test} hosted recovery\n" in text else "PENDING"
                print("RX",verdict,"hosted recovery",test)
            for kind in ("s2idle","deep"):
                if f"RX PM armed {kind}\n" in text:
                    check(boot["resume_"+kind],"unverified hosted wake from "+kind)
                    print("RX PASS hosted wake from",kind,"with XNU and WindowServer")
        else:
            print("RX PENDING hosted recovery keyboard and pointer on screen")
            print("RX PASS hosted recovery WindowServer spawn only")
        return
    if mode == "tahoe-hosted":
        check(boot["overlay"], "unverified boot media")
        check(boot["normal"] and {"root","root_trust","image4","launchd","normal","early_complete"} <= set(events),
              "installed system has not completed early boot")
        check("RX END hosted system observation" in text, "incomplete system observation")
        print("RX PASS installed-system early boot only")
        if "dsmos_wait" in events and "dsmos_registered" not in events:
            print("RX PENDING protected processes waiting for DSMOS")
        return
    check("RX END hosted diskless" in text, "incomplete diskless observation")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--report", action="store_true")
    p.add_argument("mode", choices=("hosted-kernel","hosted-kc","hosted-recovery","tahoe-hosted"))
    p.add_argument("path", type=Path)
    p.add_argument("sha256", nargs="?")
    p.add_argument("target", type=Path, nargs="?")
    p.add_argument("header", type=Path, nargs="?")
    a = p.parse_args()
    if os.geteuid() == 0:
        p.error("ordinary VM owner only")
    os.umask(0o077)
    try:
        if a.report:
            report(a.mode, a.path)
        elif a.sha256 and a.target and a.header:
            stage(a.mode,a.path,a.sha256,a.target,a.header)
        else:
            p.error("missing digest or destination")
    except (ValueError, OSError, struct.error) as err:
        sys.exit("RX HALT "+str(err))


if __name__ == "__main__":
    main()
