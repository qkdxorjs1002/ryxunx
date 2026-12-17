#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Link the Intel Linux-hosted development collection on a private Mac.

Use a specific, independently signed Apple KDK disk image as input. No
installer, kmutil install, boot-policy changes, key acquisition, or upload.
Only the assembled BootKC.kc is a VM input. Keep all work outside Git.
"""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from hosted.image import fileset
from hosted.reloc import local_pointers
from mac.kdk import check, development_kernel, digest, intel_slice, read

IMAGE_BYTES = 1181425795
IMAGE_SHA = "267c90250106e066552a62c2f6af67c1d699c3d108650aa874e1b14c964bdfe2"
LINKER_SHA = "e24ae9369154f0b89e104e1327031a8a8ad3db93ff843fae400c4ce74f7a75e7"
SYSTEM = ("26.7.4", "25G429")
# Seed only the requested extensions. kcgen resolves their KDK dependencies.
SEEDS = (
    "corecrypto", "AppleImage4", "AppleMobileFileIntegrity", "Sandbox", "pthread",
    "XnuPlatform", "apfs", "IOStorageFamily", "XnuDisk", "AppleFSCompressionTypeZlib",
    "AppleFSCompressionTypeDataless", "Quarantine", "AppleSystemPolicy", "EndpointSecurity",
    "IOSurface", "IOHIDFamily", "AppleKeyStore", "AppleCredentialManager", "ALF", "lifs",
    "HFS", "IOGraphicsFamily", "IONetworkingFamily", "IOSerialFamily", "IOAcceleratorFamily2",
    "AppleSMC", "Dont Steal Mac OS X", "XnuHID", "XnuDisplay", "XnuEthernet", "XnuBattery",
    "XnuBluetooth", "XnuDrm", "XnuCpuMetal", "IO80211Family", "IOSkywalkFamily", "XnuWiFi",
    "AppleGraphicsControl.kext/Contents/PlugIns/AppleGPUWrangler",
    "IOHIDFamily.kext/Contents/PlugIns/IOHIDSystem", "IOBluetoothFamily", "tmpfs",
)
SERVICES = frozenset("org.xnulinux.driver."+s for s in SEEDS if s.startswith("Xnu"))
REQUIRED = SERVICES | {"com.apple.security.quarantine", "com.apple.security.sandbox",
                       "com.apple.AppleGPUWrangler", "com.apple.iokit.IOBluetoothFamily",
                       "com.apple.filesystems.tmpfs",
                       "com.apple.driver.AppleSMC", "com.apple.Dont_Steal_Mac_OS_X",
                       "com.apple.iokit.IO80211Family", "com.apple.iokit.IOSkywalkFamily",
                       "com.apple.driver.AppleKeyStore", "com.apple.AppleSystemPolicy"}


def verify_package(text):
    chain = ["Software Update", "Apple Software Update Certification Authority", "Apple Root CA"]
    check(re.search(r"(?m)^[ \t]*Status: signed Apple Software[ \t]*$", text) and
          re.findall(r"(?m)^[ \t]*[123]\. ([^\r\n]+)$", text) == chain,
          "The KDK does not have the expected Apple software update signature")


def check_kit(kit):
    info = plistlib.loads(read(kit/"System/Library/CoreServices/SystemVersion.plist", 1 << 20))
    check((info.get("ProductVersion"), info.get("ProductBuildVersion")) == SYSTEM,
          "The KDK must match the installed Intel Tahoe system")
    data = intel_slice(read(kit/"System/Library/Kernels/kernel.development"))
    check(b"_mac_vnode_notify_begin_rename_swap\0" in data and
          b"_mac_vnode_notify_end_rename_swap\0" in data,
          "Unexpected KDK VFS interface")


def verify_kernel(kernel):
    development_kernel(kernel, hosted=True)
    k = intel_slice(read(kernel))
    check(all(s in k for s in (b"_vstart\0", b"_mac_vnode_notify_begin_rename_swap\0",
                                b"_mac_vnode_notify_end_rename_swap\0", b"_bsd_init\0")),
          "The hosted kernel lacks 25G429 VFS notifications")


def outside(path):
    p = path.expanduser().resolve()
    check(not any(d == ROOT or (d/".git").exists() for d in (p,*p.parents)),
          "Choose a private path outside a repository")
    return p


@contextmanager
def expanded_kit(image, output):
    check(image.is_file() and not image.is_symlink() and image.stat().st_size == IMAGE_BYTES
          and digest(image) == IMAGE_SHA, "Unrecognized KDK disk image")
    subprocess.run(["/usr/bin/hdiutil","verify","-quiet",image], check=True)
    env = dict(os.environ, LC_ALL="C", LANG="C")
    # Keep the mount separate from the auto-removed scratch tree. Never
    # walk a mount on detach failure or force-unmount someone else's disk.
    mount = Path(tempfile.mkdtemp(prefix="mount-", dir=output))
    with tempfile.TemporaryDirectory(prefix="kit-",dir=output) as tmp:
        expanded = Path(tmp)/"expanded"
        subprocess.run(["/usr/bin/hdiutil","attach","-quiet","-readonly","-nobrowse",
                        "-noautoopen","-mountpoint",mount,image], check=True)
        try:
            pkgs = list(mount.glob("*.pkg"))
            check(len(pkgs) == 1 and pkgs[0].is_file() and not pkgs[0].is_symlink(),
                  "Expected one flat Apple package")
            pkg = pkgs[0]
            receipt = subprocess.check_output(["/usr/sbin/pkgutil","--check-signature",pkg],
                                              text=True,env=env)
            verify_package(receipt)
            print("RX VERIFIED Apple KDK package 25G429", flush=True)
            subprocess.run(["/usr/sbin/pkgutil","--expand-full",pkg,expanded],env=env,check=True)
        finally:
            subprocess.run(["/usr/bin/hdiutil","detach","-quiet",mount],check=True)
            mount.rmdir()
        kit = expanded/"KDK.pkg/Payload"
        check_kit(kit)
        yield kit


def plan(linker, kernel, kit, drivers, target):
    extensions = kit/"System/Library/Extensions"
    cmd = [sys.executable, "-I", str(linker), "-k", str(kernel), "-e", str(extensions),
           "-s", str(extensions/"System.kext"), "-o", str(target)]
    for name in SEEDS:
        parent = drivers if name.startswith("Xnu") else extensions
        cmd.append(str(parent/(name+".kext")))
    return cmd


def build(args):
    check(sys.platform=="darwin" and os.geteuid()!=0 and not os.environ.get("GITHUB_ACTIONS"),
          "Use a regular account on your local Mac")
    kernel, drivers, dmg, out = map(outside, (args.kernel,args.drivers,args.dmg,args.out))
    linker = args.tree.expanduser().resolve()/"x86/kcgen/kcgen.py"
    check(linker.is_file() and digest(linker)==LINKER_SHA, "Unexpected kcgen revision")
    verify_kernel(kernel)
    for name in SEEDS:
        if not name.startswith("Xnu"):
            continue
        contents = drivers/(name+".kext/Contents")
        binary = contents/"MacOS"/name
        info = plistlib.loads(read(contents/"Info.plist",1<<20))
        check(binary.resolve()==binary and info.get("CFBundleIdentifier")=="org.xnulinux.driver."+name
              and info.get("CFBundleExecutable")==name, "Unexpected driver: "+name)
        intel_slice(read(binary))
    os.umask(0o077)
    out.mkdir(mode=0o700)
    dest = out/"BootKC.kc"
    with expanded_kit(dmg,out) as kit, tempfile.TemporaryDirectory(prefix="link-",dir=out) as tmp:
        target = Path(tmp)/"BootKC.kc"
        with (out/"link.log").open("xb") as log:
            subprocess.run(plan(linker,kernel,kit,drivers,target),stdout=log,
                           stderr=subprocess.STDOUT,check=True)
        blob = read(target, 256<<20)
        names = fileset(blob)
        check(REQUIRED <= names, "Missing security policy or hardware service")
        slots = local_pointers(blob)
        target.chmod(0o600)
        target.rename(dest)
    print("RX BUILT 25G429 hosted BootKC images=%d local GOT=%d" % (len(names),len(slots)))
    print("Private BootKC SHA-256", digest(dest))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("tree","kernel","drivers","dmg","out"):
        parser.add_argument("--"+arg,type=Path,required=True)
    args = parser.parse_args()
    try:
        build(args)
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit("Private collection stopped: "+str(exc))


if __name__ == "__main__":
    main()
