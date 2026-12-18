# SPDX-License-Identifier: GPL-2.0-only
"""Link our Intel runtime probe locally. Only the guest supplies the frameworks."""
from __future__ import annotations

import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parent


def framework(name: str, version: str = "A") -> str:
    return f"/System/Library/Frameworks/{name}.framework/Versions/{version}/{name}"


# The only imports the probe may use. No SDK text or implementation is shipped.
INTERFACES = {
    "/usr/lib/libSystem.B.dylib": ("dyld_stub_binder", "_printf", "_puts", "_strcmp",
                                  "_mach_task_self_", "___bzero",
                                  "___stack_chk_fail", "___stack_chk_guard"),
    framework("IOKit"): (
        "_IOServiceOpen", "_IOServiceClose", "_IOObjectRelease",
        "_IOServiceMatching", "_IOServiceGetMatchingService", "_IOConnectCallScalarMethod",
    ),
    "/usr/lib/libobjc.A.dylib": (
        "__objc_empty_cache", "_objc_alloc", "_objc_autoreleasePoolPop",
        "_objc_autoreleasePoolPush", "_objc_msgSend",
    ),
    framework("Foundation", "C"): (
        "_OBJC_CLASS_$_NSObject", "_OBJC_METACLASS_$_NSObject",
        "_OBJC_CLASS_$_NSString", "_OBJC_CLASS_$_NSDate", "_OBJC_CLASS_$_NSRunLoop",
    ),
    framework("CoreBluetooth"): ("_OBJC_CLASS_$_CBCentralManager",),
    framework("CoreGraphics"): (
        "_CGEventSourceButtonState", "_CGEventSourceCounterForEventType",
        "_CGMainDisplayID", "_CGDisplayCopyDisplayMode", "_CGDisplayModeGetPixelWidth",
        "_CGDisplayModeGetPixelHeight", "_CGDisplayModeGetWidth", "_CGDisplayModeGetHeight",
        "_CGDisplayModeGetRefreshRate", "_CGDisplayModeRelease",
    ),
    framework("CoreWLAN"): ("_OBJC_CLASS_$_CWWiFiClient",),
    framework("Metal"): ("_MTLCreateSystemDefaultDevice",),
}


def imports(directory: Path) -> list[Path]:
    result = []
    for i, (name, symbols) in enumerate(INTERFACES.items()):
        path = directory / f"imports{i}.tbd"
        path.write_text(
            "--- !tapi-tbd\n"
            "tbd-version: 4\n"
            "targets: [ x86_64-macos ]\n"
            f"install-name: '{name}'\n"
            "exports:\n"
            "  - targets: [ x86_64-macos ]\n"
            "    symbols: [ " + ", ".join(repr(s) for s in symbols) + " ]\n"
            "...\n", encoding="ascii"
        )
        result.append(path)
    return result


def build(out: Path, drm: Path = SOURCE.parent / "upstream/gpu/xnu-drm") -> str:
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        work = Path(tmp)
        obj = work / "probe.o"
        client = work / "client.o"
        app = work / "rxprobe"
        subprocess.run([
            "clang-19", "--target=x86_64-apple-macos13", "-Oz", "-std=c11",
            "-Wall", "-Wextra", "-Werror", "-fno-objc-arc", "-fno-modules",
            "-nostdinc", "-c", SOURCE / "probe.m", "-o", obj,
        ], check=True)
        subprocess.run([
            "clang-19", "--target=x86_64-apple-macos13", "-Oz", "-std=c11",
            "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-nostdlibinc",
            "-I", drm,
            "-I", SOURCE.parent / "linux", "-I", SOURCE.parent / "xnu",
            "-c", SOURCE / "venus_client.c", "-o", client,
        ], check=True)
        subprocess.run([
            "ld64.lld-19", "-arch", "x86_64", "-platform_version", "macos",
            "13.0", "26.5", "-adhoc_codesign", "-sectcreate", "__TEXT",
            "__info_plist", SOURCE / "probe.plist", "-o", app, obj, client, *imports(work),
        ], check=True)
        blob = app.read_bytes()
        if blob[:8] != bytes.fromhex("cffaedfe07000001"):
            raise ValueError("expected a thin x86_64 Mach-O")
        # Nothing else can be served from the guest test port.
        out.mkdir(mode=0o700)
        with (out / "rxprobe").open("xb") as target:
            target.write(blob)
        return hashlib.sha256(blob).hexdigest()


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit("usage: python3 -m hosted.probe_build NEW_DIRECTORY [DRM_INCLUDE_DIR]")
    print("RX BUILT recovery rxprobe SHA256", build(*map(Path, sys.argv[1:])))
