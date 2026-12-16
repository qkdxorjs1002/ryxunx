#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check a visible, isolated recovery run against serial and scanout evidence.
Never classify a recovery session as an installed desktop or hosted XNU.
"""
import argparse
from pathlib import Path
import re

from PIL import Image, ImageChops


def gui_frames(lines, folder, resolution):
    cursor = None
    for line in lines:
        match = re.fullmatch(r"RX POINTER submitted (8000|24000)", line)
        if match:
            cursor = int(match[1])
            continue
        shot = re.fullmatch(r"RX FRAME (tmp[0-9A-Za-z_-]{4,32}\.png)", line)
        if not shot:
            continue
        target, cursor = cursor, None
        path = folder / shot[1]
        if not target or path.is_symlink() or not path.is_file():
            continue
        if path.stat().st_size > 32 << 20:
            raise ValueError("unbounded screenshot")
        with Image.open(path, formats=["PNG"]) as png:
            if png.size != resolution:
                continue
            frame = png.convert("RGB")
        # A blue highlight and light text are visible in the central panel of
        # the language list. Black scanout, Apple logo and console are insufficient.
        w, h = resolution
        region = frame.crop((w//2-142, h//2-155, w//2+142, h//2+210))
        colors = region.getcolors(region.width*region.height)
        blue = sum(n for n,(r,g,b) in colors if b > 160 and b > r+80 and b > g+50)
        light = sum(n for n,color in colors if min(color) > 170)
        if blue >= 500 and light >= 80:
            yield target, frame


def cursor_moved(previous, current):
    x1, before = previous
    x2, after = current
    if x1 == x2 or before.size != after.size:
        return False
    w,h = after.size
    diff = ImageChops.difference(before, after)
    # Quantized virtual USB coordinates, allowing pointer shadow and hotspot.
    for x in (x1,x2):
        cx, cy = x*w//32767, 16000*h//32767
        box = (cx-12,cy-12,cx+42,cy+48)
        changes = diff.crop(box).getbbox()
        if not changes or changes[2]-changes[0] < 5 or changes[3]-changes[1] < 10:
            return False
        diff.paste((0,0,0),box)
    # A full repaint, text-mode scroll or screen transition is not cursor motion.
    return diff.getbbox() is None


def evaluate(path, folder, resolution):
    if path.stat().st_size > 64 << 20:
        raise ValueError("unexpected serial log size")
    log = path.read_text(errors="replace")
    lines = log.splitlines()
    devices = set(re.findall(r"AppleUserUSBHostHIDDevice-(0x[0-9a-f]+)::start\(.*?\) ok", log))
    checks = {
        "intel-darwin": bool(re.search(r"Darwin Kernel Version 25\..*RELEASE_X86_64", log)),
        "apfs": "mount-complete volume macOS Base System" in log,
        "launchd": "hello, launchd" in log and "BaseSystem environment starting." in log,
        "sip": "System Integrity Protection is engaged." in log,
        "windowserver": "Successfully spawned WindowServer[" in log,
        "recovery-agent": "Successfully spawned RecoveryOS Agent[" in log,
        "keyboard-tablet": len(devices) >= 2 and "unambiguous mouse: 1, unambiguous keyboard: 1" in log,
        "language-chooser": bool(re.search(r"Language Chooser\[\d+\]: show choice window", log)),
        "no-panic-or-acpi-timeout": not re.search(r"panic\(|panic:|busy timeout\[.*AppleACPICPU", log, re.I),
    }
    previous = None
    stable = False
    for shot in gui_frames(lines, folder, resolution):
        if previous is not None and cursor_moved(previous, shot):
            stable = True
        previous = shot
    checks["highlight-and-text"] = previous is not None
    checks["pointer-on-stable-ui"] = stable
    return checks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("frames", type=Path)
    parser.add_argument("--size", choices=("2560x1600","2560x1440","1280x800"), default="2560x1600")
    args = parser.parse_args()
    checks = evaluate(args.log, args.frames, tuple(map(int,args.size.split("x"))))
    for label, ok in checks.items():
        print("RX RECOVERY", "PASS" if ok else "FAIL", label)
    if not all(checks.values()):
        raise SystemExit(1)
    print(f"RX RECOVERY PASS standalone-screen={args.size} installed-desktop=0 hosted=0")


if __name__ == "__main__":
    main()
