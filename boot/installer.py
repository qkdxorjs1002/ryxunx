#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Select the exact staged or installed Intel Preboot group on a private VM disk."""
import argparse
import os
from pathlib import Path
import plistlib
import stat
import sys

if __package__:
    from . import preboot
else:
    import preboot

check = preboot.check
BOOT = "/macOS Install Data/Locked Files/Boot Files"
KC = "/BootKernelExtensions.kc"
MSU = "/com.apple.installer"
FLAGS = ("-no_panic_dialog -rootdmg-ramdisk "
         "auth-root-dmg=file:///macOS%20Install%20Data/BaseSystem.dmg "
         "lca-boot-mode=autoinstall-msu")
RESTORE = ("-no_panic_dialog -restore -logOnCrash -rootdmg-ramdisk "
           "auth-root-dmg=file:///com.apple.installer/x86_64SURamDisk.dmg")


def asset(volume, path, limit):
    entry = volume.get_file_entry_by_path(path)
    check(entry is not None and stat.S_ISREG(entry.file_mode) and 0 < entry.size <= limit,
          "missing or invalid installer asset " + path.rsplit("/", 1)[-1])
    return entry


def info(volume, path):
    f = asset(volume, path, 65536)
    data = f.read(f.size)
    check(len(data) == f.size, "short property list")
    value=plistlib.loads(data)
    check(isinstance(value, dict), "expected an installer property dictionary")
    return value


def compare(v, path, source):
    f = asset(v, path, 2 << 30)
    check(source.is_file() and not source.is_symlink() and f.size == source.stat().st_size,
          "installer asset size differs from private media")
    with source.open("rb") as official:
        for offset in range(0, f.size, 1 << 20):
            size = min(1 << 20, f.size - offset)
            data = f.read(size)
            check(len(data) == size and data == official.read(size),
                  "installer asset differs from private media")


def select(volumes):
    pre = [v for v in volumes if v.name == "Preboot"]
    check(len(pre) == 1, "need a single Preboot volume")
    entries = [(key, path + MSU, build) for key, path, build in preboot.boot_entries(pre[0])
               if pre[0].get_file_entry_by_path(path + MSU + "/com.apple.Boot.plist")]
    check(len(entries) == 1, "need a single staged Intel installation")
    key, path, build = entries[0]
    check(build and build[0].startswith("25") and build[1].split(".")[0] == "26",
          "expected Tahoe installer")
    target = [v for v in volumes if preboot.identifier(v.identifier) == key]
    check(len(target) == 1 and target[0].name in ("ryxunx", "ryxunx - Data"),
          "expected the private ryxunx target")
    check(preboot.system_info(target[0]) is None, "target already has a system")
    restore = target[0].name == "ryxunx - Data"
    entries = [(pre[0], path)]
    if restore:
        systems = [v for v in volumes if v.name == "ryxunx"]
        check(len(systems) == 1 and preboot.system_info(systems[0]) == build,
              "missing or inconsistent System volume for the restore phase")
    else:
        entries.append((target[0], BOOT))
    expected = {"Kernel Cache": (MSU if restore else BOOT) + KC,
                "Kernel Flags": RESTORE if restore else FLAGS, "Root UUID": key}
    for v, base in entries:
        check(info(v, base + "/com.apple.Boot.plist") == expected,
              "unexpected MSU root, kernel or startup flags")
        ver = info(v, base + "/SystemVersion.plist")
        check((ver.get("ProductBuildVersion"), ver.get("ProductVersion")) == build,
              "inconsistent installer versions")
    return pre[0], path, target[0], key, build


def select_system(volumes, *, normal_only=False):
    """Only the committed Preboot view is authoritative for a sealed root."""
    pre = [v for v in volumes if v.name == "Preboot"]
    data = [v for v in volumes if v.name == "ryxunx - Data"]
    system = [v for v in volumes if v.name == "ryxunx"]
    check(len(pre) == len(data) == len(system) == 1, "expected one ryxunx volume group")
    key = preboot.identifier(data[0].identifier)
    check(key != preboot.identifier(system[0].identifier), "duplicate volume identifiers")
    entries = [(path, version) for name, path, version in preboot.boot_entries(pre[0]) if name == key]
    check(len(entries) == 1, "missing active Preboot group")
    prefix, build = entries[0]
    check(build and build[0].startswith("25") and build[1].split(".")[0] == "26",
          "unrecognized system version")
    check(not pre[0].get_file_entry_by_path(prefix + MSU + "/com.apple.Boot.plist"),
          "installation still pending")
    base = prefix + "/System/Library/CoreServices"
    conf = prefix + "/Library/Preferences/SystemConfiguration/com.apple.Boot.plist"
    check(info(pre[0], conf) == {"Kernel Flags": ""}, "unexpected system startup flags")
    extra = base + "/com.apple.Boot.plist"
    if pre[0].get_file_entry_by_path(extra) is not None:
        check(not normal_only, "finish template migration before taking a read-only boot sample")
        # The last install pass boots the signed Base System and removes
        # this temporary override. Subsequent boots use the normal plist.
        check(info(pre[0], extra) == {
            "Kernel Cache": r"boot\System\Library\KernelCollections\BootKernelExtensions.kc",
            "Kernel Flags": "-bsdmgroot"}, "unrecognized post-install startup configuration")
        print("RX Preboot post-install", file=sys.stderr)
    else:
        print("RX Preboot normal", file=sys.stderr)
    for suffix in ("", ".x86legacyap.im4m"):
        asset(pre[0], prefix + "/usr/standalone/OS.dmg.root_hash" + suffix, 1 << 20)
    return pre[0], prefix, key, build


def pending(volumes):
    """Never guess 'installed' when a pending installer is inconsistent."""
    pre = [v for v in volumes if v.name == "Preboot"]
    check(len(pre) == 1, "need a single Preboot volume")
    return any(pre[0].get_file_entry_by_path(p + MSU + "/com.apple.Boot.plist") is not None
               for _, p, _ in preboot.boot_entries(pre[0]))


def original_loaders(media, directory, pre, path, target, build):
    """Compare both installer copies against the verified Intel recovery disk."""
    import pyfsapfs
    root = Path(__file__).resolve().parents[1]
    check(directory.is_absolute() and directory.resolve() == directory
          and root not in (directory, *directory.parents) and directory.is_dir(),
          "use a private external firmware directory")
    installed = target is None
    origin_boot = "/usr/standalone/i386/boot.efi" if installed else "/System/Library/CoreServices/boot.efi"
    files = (("apfs.efi", "/usr/standalone/i386/apfs.efi", "apfs.efi"),
             ("boot.efi", origin_boot, "reference"))
    with preboot.offline(media.resolve()/"BaseSystem.raw") as fd:
        parts = preboot.containers(fd)
        check(len(parts) == 1, "expected a single recovery partition")
        c = pyfsapfs.container()
        c.open_file_object(parts[0], mode="r")
        try:
            bases = [v for v in c.volumes if not v.is_locked() and v.name == "macOS Base System"]
            check(len(bases) == 1 and preboot.system_info(bases[0]) == build,
                  "BaseSystem version mismatch")
            for name, origin, dest in files:
                ref = asset(bases[0], origin, 4 << 20)
                data = ref.read(ref.size)
                check(len(data) == ref.size and data[:2] == b"MZ", "invalid local EFI file")
                # The installed Preboot has no copy of apfs.efi. Read the
                # driver from the verified Base System of the same build.
                copies = [] if installed and name == "apfs.efi" else [(pre, path)]
                if not installed and target.name == "ryxunx":
                    copies.append((target, BOOT))
                for v, folder in copies:
                    peer = asset(v, folder + "/" + name, 4 << 20)
                    check(peer.size == len(data) and peer.read(peer.size) == data,
                          "staged EFI differs from local recovery")
                with (directory/dest).open("xb") as out:
                    out.write(data)
        finally:
            c.close()


def verify(image, media, firmware, *, lease=None, installed=False, normal_only=False):
    import pyfsapfs
    check(image.name == "target.raw" and image.parent.name == "tahoe-vm",
          "use the private tahoe-vm target")
    with preboot.offline(image, lease) as fd:
        parts = preboot.containers(fd)
        check(len(parts) == 1, "expected one APFS container")
        ap = pyfsapfs.container()
        ap.open_file_object(parts[0], mode="r")
        try:
            volumes = [v for v in ap.volumes if not v.is_locked()]
            if installed is None:
                installed = not pending(volumes)
            if installed:
                pre, prefix, key, build = select_system(volumes, normal_only=normal_only)
                compare(pre, prefix + "/boot/System/Library/KernelCollections" + KC,
                        media/"BootKernelExtensions.kc")
                original_loaders(media, firmware, pre, prefix + "/System/Library/CoreServices",
                                 None, build)
                print("RX Preboot", *build, "system group, root hash files, EFI and KC present",
                      file=sys.stderr)
                return key, "tahoe-start"
            pre, path, target, key, build = select(volumes)
            restore = target.name == "ryxunx - Data"
            if restore:
                ram = MSU + "/x86_64SURamDisk"
                source = media/"x86_64SURamDisk.dmg"
            else:
                ram = "/macOS Install Data/BaseSystem"
                source = media/"x86_64BaseSystem.dmg"
            asset(target, ram + ".chunklist", 1 << 20)
            compare(pre, path + KC, media/"BootKernelExtensions.kc")
            compare(target, (MSU if restore else BOOT) + KC, media/"BootKernelExtensions.kc")
            compare(target, ram + ".dmg", source)
            original_loaders(media, firmware, pre, path, target, build)
            print("RX MSU", *build, "matched both kernel collections and", source.name, file=sys.stderr)
            return key, "tahoe-msu"
        finally:
            ap.close()


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("image", type=Path)
    cli.add_argument("media", type=Path)
    cli.add_argument("--lease-fd", type=int)
    cli.add_argument("--firmware", type=Path, required=True, help="verify Apple's local APFS and boot loaders")
    cli.add_argument("--installed", action="store_true", help="select the installed Preboot group only")
    cli.add_argument("--normal-only", action="store_true", help="refuse any post-install mode")
    opts = cli.parse_args()
    if opts.normal_only and not opts.installed:
        cli.error("--normal-only requires --installed")
    if os.geteuid() == 0:
        sys.exit("Use the ordinary lab account")
    try:
        os.umask(0o077)
        key, _ = verify(opts.image, opts.media, opts.firmware,
                        lease=opts.lease_fd, installed=opts.installed, normal_only=opts.normal_only)
        sys.stdout.write(key)
    except (OSError, ValueError, plistlib.InvalidFileException) as e:
        sys.exit(f"Cannot select Intel installer ({e})")
