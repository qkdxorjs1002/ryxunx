# SPDX-License-Identifier: GPL-2.0-only
"""Read QMP from our own private Unix socket. Verify the guest's scanout."""
import json
import os
import socket
import sys
import time
from pathlib import Path


class Monitor:
    def __init__(self, folder):
        self.folder = folder
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(4)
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

    def check_frame(self):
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

    def exercise(self):
        deadline = time.monotonic() + 10
        while not self.check_frame():
            if time.monotonic() > deadline:
                raise RuntimeError("unexpected scanout dimensions or pixel values")
            time.sleep(0.1)
        print("RX PASS scanout=2560x1600 pixels=6", flush=True)
        # Evdev suppresses unchanged ABS values. Exercise a motion on every
        # run, including when the USB controller retained its last sample.
        for x, y in ((4000, 5000), (23000, 10000)):
            events = [{"type": "abs", "data": {"axis": axis, "value": value}}
                      for axis, value in [("x", x), ("y", y)]]
            self.run("input-send-event", events=events)
        for down in (True, False):
            self.run("input-send-event", events=[{"type":"key", "data":{"down":down,
                     "key":{"type":"qcode","data":"a"}}}])

    def wake(self):
        deadline = time.monotonic() + 20
        while self.run("query-status")["status"] != "suspended":
            if time.monotonic() > deadline:
                self.run("quit")
                raise RuntimeError("guest did not enter S3")
            time.sleep(0.05)
        self.run("system_wakeup")
        print("RX PASS QMP observed suspended, requested wake", flush=True)


def main():
    folder = Path(sys.argv[1]).resolve()
    tested = False
    failed = False
    monitor = None
    for line in sys.stdin.buffer:
        sys.stdout.buffer.write(line)
        sys.stdout.buffer.flush()
        if b"RX CHECK scanout" in line:
            if monitor is None:
                monitor = Monitor(folder)
            try:
                monitor.exercise()
                tested = True
            except (OSError, RuntimeError) as exc:
                print("RX FAIL scanout:", exc, flush=True)
                failed = True
        if b"RX CHECK guest-s3" in line:
            monitor.wake()
    if failed or not tested:
        raise SystemExit("Visual verification incomplete")


if __name__ == "__main__":
    main()
