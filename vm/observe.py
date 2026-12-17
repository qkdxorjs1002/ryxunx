# SPDX-License-Identifier: GPL-2.0-only
"""Read QMP from our own private Unix socket. Verify the guest's scanout."""
import json
import os
import re
import socket
import sys
import time
from pathlib import Path
if __package__:
    from .battery import telemetry
else:
    from battery import telemetry


def font_bytes(root):
    source = (root/"osfmk/console/iso_font.c").read_text()
    body = source.split("unsigned char iso_font[256 * 16] = {",1)[1].split("};",1)[0]
    body = re.sub(r"/\*.*?\*/","",body,flags=re.S)
    font = bytes(int(x, 0) for x in body.split(",") if x.strip())
    if len(font) != 4096:
        raise ValueError("Unexpected XNU console font")
    return font


def console_lines(wake, cpus, charge):
    return (
            (160,4,0x53dcc3,"ryxunx"),
            (276,4,0xe6f1ff,"Darwin 25  /  x86_64  /  Early console"),
            (460,3,0x9bb3c9,f"Platform Expert   {cpus} logical CPUs"),
            (764,3,0x9bb3c9,f"Battery           {76 if charge else 75}%"),
            (840,3,0x9bb3c9,"Power             " + ("AC charging" if charge else "on battery ")),
            (936,3,0x53dcc3,f"Resume count      {wake}   "))


def console_pixels(rgb, portrait, font, wake, cpus, charge, mirror=False):
    """Independently compare XNU's rendered glyphs with both KMS heads."""
    width = 1920 if mirror else (1600 if portrait else 2560)
    if len(rgb) != (1920*1080 if mirror else 2560*1600)*3:
        return False
    for sy, scale, color, text in console_lines(wake, cpus, charge):
        ink = color.to_bytes(3, "big")
        end = 160 + len(text)*8*scale
        # 2560x1600 to a centred 1728x1080 image. Evaluate at the centre
        # of each output pixel. Only the panel is physically rotated.
        if mirror:
            cols = [(96+x, (2*x+1)*20//27) for x in range(1728)]
            rows = [(y, (2*y+1)*20//27) for y in range(1080)]
        else:
            cols = [(x,x) for x in range(160, end)]
            rows = [(y,y) for y in range(sy, sy+16*scale)]
        glyphs = [(x,(u-160)//scale) for x,u in cols if 160 <= u < end]
        for y,v in rows:
            if not sy <= v < sy+16*scale:
                continue
            for x,col in glyphs:
                bits = font[ord(text[col//8])*16+(v-sy)//scale]
                offset = ((x*width + 1599-y) if portrait and not mirror else y*width+x)*3
                want = ink if bits & (1 << (col%8)) else b"\0\0\0"
                if rgb[offset:offset+3] != want:
                    return False
    return True


def radeon_pixels(f, portrait=False, mirror=False):
    """Check the second pass after virtio, guest KMS and optional scaling."""
    offset = f.tell()
    width = 1920 if mirror else (1600 if portrait else 2560)
    # Check both sides of viewport, scissor and colour transitions. The
    # moving software cursor stays outside this set.
    xs = (0, 95, 96, 143, 144, 151, 320, 960, 1735, 1736, 1823, 1824, 1919) if mirror else (
        0, 70, 71, 127, 128, 191, 192, 1300, 2428, 2429, 2559)
    ys = (0, 24, 25, 48, 122, 972, 1036, 1037, 1079) if mirror else (
        0, 36, 37, 63, 64, 127, 128, 1536, 1537, 1599)
    for dy in ys:
        for dx in xs:
            if mirror:
                x, y = (2*(dx-96)+1)*20//27, (2*dy+1)*20//27
            else:
                x, y = dx, dy
            inside = 71 <= x < 2429 and 37 <= y < 1537
            want = bytes((255*(x//64%2), 255*(y//64%2), 255)) if inside else bytes(3)
            u, v = (1599-y, x) if portrait and not mirror else (dx, dy)
            f.seek(offset+3*(v*width+u))
            if f.read(3) != want:
                return False
    return True


class Monitor:
    def __init__(self, folder):
        self.folder = folder
        self.charge = False
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(12)
        self.sock.connect(str(folder / "monitor"))
        self.stream = self.sock.makefile("rb")
        if "QMP" not in json.loads(self.stream.readline()):
            raise RuntimeError("missing QMP greeting")
        self.run("qmp_capabilities")

    def run(self, command, **args):
        req = {"execute": command, "arguments": args}
        self.sock.sendall(json.dumps(req).encode() + b"\n")
        while True:
            msg = json.loads(self.stream.readline())
            if "error" in msg:
                raise RuntimeError(msg["error"])
            if "return" in msg:
                return msg["return"]

    def check_frame(self, console=None, raster=False):
        path = self.folder / "frame.ppm"
        self.run("screendump", filename=str(path))
        with path.open("rb") as f:
            if f.readline().strip() != b"P6":
                raise RuntimeError("QEMU screenshot must be PPM")
            w, h = map(int, f.readline().split())
            portrait = os.environ["PANEL"] == "portrait"
            size = (1600, 2560) if portrait else (2560, 1600)
            if (w, h) != size or f.readline().strip() != b"255":
                return False
            if raster:
                return radeon_pixels(f, portrait=portrait)
            if console is not None:
                return console_pixels(f.read(w*h*3), portrait, *console)
            offset = f.tell()
            for x, y, color in [(640,400,0x1c415e), (1920,400,0x2ab898),
                                (640,1200,0xf8be56), (1920,1200,0xcd4e67),
                                (1280,200,0xffffff), (135,800,0xffffff)]:
                if portrait:
                    x, y = 1599 - y, x
                f.seek(offset + (y*w + x)*3)
                if f.read(3) != color.to_bytes(3, "big"):
                    return False
        return True

    def check_mirror(self, console=None, raster=False):
        path = self.folder / "external.ppm"
        self.run("screendump", device="rx-secondary", head=0, filename=str(path))
        with path.open("rb") as f:
            if (f.readline().strip(),f.readline().strip(),f.readline().strip()) != (b"P6",b"1920 1080",b"255"):
                return False
            if raster:
                return radeon_pixels(f, mirror=True)
            if console is not None:
                return console_pixels(f.read(), False, *console, mirror=True)
            offset = f.tell()
            for x,y,color in ((94,270,0),(96,270,0xffffff),(1824,810,0),
                              (528,270,0x1c415e),(1392,270,0x2ab898),
                              (528,810,0xf8be56),(1392,810,0xcd4e67)):
                f.seek(offset+(y*1920+x)*3)
                if f.read(3) != color.to_bytes(3,"big"):
                    return False
        return True

    def exercise(self, console=None, raster=False):
        if console:
            console = (*console, self.charge)
        deadline = time.monotonic() + 40
        while not self.check_frame(console, raster):
            if time.monotonic() > deadline:
                raise RuntimeError("unexpected scanout dimensions or pixel values")
            time.sleep(0.5)
        if raster:
            print("RX PASS Radeon scanout=2560x1600 BGRA8", flush=True)
        elif console is None:
            print("RX PASS scanout=2560x1600 pixels=6", flush=True)
        else:
            print(f"RX PASS XNU console glyphs wake={console[1]} cpus={console[2]}",flush=True)
        if os.environ.get("RX_MIRROR") == "1":
            while not self.check_mirror(console, raster):
                if time.monotonic() > deadline:
                    raise RuntimeError("unexpected second scanout or letterboxing")
                time.sleep(.5)
            if raster:
                print("RX PASS Radeon mirror=1920x1080 BGRA8", flush=True)
            elif console:
                print(f"RX PASS XNU mirror glyphs wake={console[1]} ac={int(self.charge)}", flush=True)
            else:
                print("RX PASS mirror=1920x1080 fit=1728x1080 border=96",flush=True)
        # Evdev suppresses unchanged ABS values. Exercise a motion on every
        # run, including when the USB controller retained its last sample.
        for x, y in ((4000, 5000), (23000, 10000)):
            events = [{"type": "abs", "data": {"axis": axis, "value": value}}
                      for axis, value in [("x", x), ("y", y)]]
            self.run("input-send-event", events=events)

    def keyboard(self):
        for down in (True, False):
            self.run("input-send-event", events=[{"type":"key", "data":{"down":down,
                     "key":{"type":"qcode","data":"a"}}}])

    def wake(self):
        deadline = time.monotonic() + 50
        while self.run("query-status")["status"] != "suspended":
            if time.monotonic() > deadline:
                self.run("quit")
                raise RuntimeError("guest did not enter S3")
            time.sleep(0.05)
        telemetry(self.folder, charge=False)
        self.charge = False
        self.run("system_wakeup")
        print("RX PASS QMP observed suspended, requested wake", flush=True)

    def power_button(self):
        # s2idle keeps QEMU running. Inject the guest ACPI power-button
        # event through this disposable machine's monitor only. Guest
        # suspend statistics and clock readings establish a real resume.
        if self.run("query-name").get("name") != "ryxunx | x86_64 | GPD validation":
            raise RuntimeError("Unexpected VM for ACPI button")
        time.sleep(7)
        if self.run("query-status")["status"] != "running":
            raise RuntimeError("Unexpected s2idle VM state")
        telemetry(self.folder, charge=True)
        self.charge = True
        self.run("system_powerdown")
        print("RX CHECK sent guest ACPI power button", flush=True)

    def live_charger(self, charge):
        if (self.run("query-name").get("name") != "ryxunx | x86_64 | GPD validation"
                or self.run("query-status")["status"] != "running" or self.charge == charge):
            raise RuntimeError("unexpected VM or live charger transition")
        telemetry(self.folder, charge=charge)
        self.charge = charge


def main():
    folder = Path(sys.argv[1]).resolve()
    tested = 0
    waiting = False
    failed = False
    monitor = None
    console = None
    wakes = []
    rendered = 0
    keyboard_pending = False
    for line in sys.stdin.buffer:
        sys.stdout.buffer.write(line)
        sys.stdout.buffer.flush()
        event = re.fullmatch(rb"RX CHECK XNU console wake=(\d+) cpus=(\d+)", line.strip())
        if b"RX CHECK scanout" in line or event or line.strip() == b"RX CHECK Radeon scanout":
            if waiting or keyboard_pending:
                raise RuntimeError("Missing display handoff")
            waiting = True
            console = None
            raster = line.strip() == b"RX CHECK Radeon scanout"
            if event:
                wake, cpus = int(event[1]), int(event[2])
                if wake != len(wakes) or not 1 <= cpus <= 99:
                    raise RuntimeError("Invalid console epoch")
                font = font_bytes(Path(os.environ["XNU_SRC"]))
                console = font, wake, cpus
        # A CPU-limited VM can take time to acquire DRM. Never saturate
        # QEMU with full-frame reads before the presenter has a surface.
        if waiting and b"xnu-vt: hosted " in line:
            waiting = False
            if monitor is None:
                monitor = Monitor(folder)
            try:
                monitor.exercise(console, raster)
                keyboard_pending = True
                if raster:
                    rendered += 1
                elif console:
                    wakes.append(console[1])
                else:
                    tested += 1
            except (OSError, RuntimeError) as exc:
                print("RX FAIL scanout:", exc, flush=True)
                failed = True
        if line.strip() == b"RX CHECK usb-keyboard":
            if not keyboard_pending:
                raise RuntimeError("unsolicited keyboard request")
            monitor.keyboard()
            keyboard_pending = False
        if b"RX CHECK guest-s3" in line:
            monitor.wake()
        if b"RX CHECK guest-s2idle-button" in line:
            monitor.power_button()
        change = re.fullmatch(rb"RX CHECK live charger=([01])", line.strip())
        if change:
            if monitor is None or waiting:
                raise RuntimeError("missing monitor for live charger")
            monitor.live_charger(change[1] == b"1")
    expected = 2 + int(os.environ.get("RX_IDLE", "0"))
    if (failed or waiting or keyboard_pending or tested != expected or (wakes and len(wakes) != expected)
            or rendered != int(os.environ.get("RX_M2V", "0"))):
        raise SystemExit("Visual verification incomplete")


if __name__ == "__main__":
    main()
