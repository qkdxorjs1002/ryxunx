# SPDX-License-Identifier: GPL-2.0-only
"""Require a QEMU-created copy-on-write overlay before the first instruction."""
import os
from pathlib import Path
import subprocess
import sys
import time

from boot.private_vm import SIZE
from vm.battery import telemetry
from vm.observe import Monitor


def check_devices(devices, disk):
    expected = SIZE
    if disk.name == "BaseSystem.raw":
        from hosted.recovery import BYTES
        expected = BYTES
    selected = [row["inserted"] for row in devices
                if row.get("device") == "target" and "inserted" in row]
    if len(selected) != 1:
        raise ValueError("NVMe target missing")
    drive = selected[0]
    top = drive.get("image", {})
    base = top.get("backing-image", {})
    if not (drive.get("ro") is False and drive.get("drv") == "qcow2" and
            drive.get("backing_file_depth") == 1 and top.get("format")=="qcow2" and
            base.get("format") == "raw" and top.get("virtual-size") == base.get("virtual-size") == expected
            and base.get("filename") == str(disk) and top.get("filename") != str(disk)
            and "backing-image" not in base):
        raise ValueError("unverified temporary overlay")


DISCHARGING = b"XnuBattery: Battery, 75% (3130/4174 mAh), discharging"
CHARGING = b"XnuBattery: AC, 76% (3172/4174 mAh), charging"


def exercise_power(proc, root):
    """Change the ACPI fixture only after XNU has acknowledged each state."""
    pending = b""
    deadline = time.monotonic()+10
    with (root/"serial").open("rb") as stream:
        for event, charge in ((DISCHARGING, True), (CHARGING, False), (DISCHARGING, None)):
            while proc.poll() is None and time.monotonic()<deadline:
                data = stream.read(65536)
                pending += data
                if event in pending:
                    pending = pending.split(event, 1)[1]
                    if charge is None:
                        print("RX VERIFIED hosted IOPMPowerSource discharge-charge-discharge",
                              file=sys.stderr, flush=True)
                    else:
                        telemetry(root/"qemu.power", charge)
                    break
                pending = pending[-len(event):]
                if not data:
                    time.sleep(.1)
            else:
                return


def touches(slot, phase, x=0, y=0):
    ident = -1 if phase == "end" else slot+1

    def contact(kind, axis, value):
        return {"type": "mtt", "data": {"type": kind, "slot": slot, "tracking-id": ident,
                                        "axis": axis, "value": value}}

    packet = [contact(phase, "x", 0)]
    if phase != "end":
        packet.extend((contact("data", "x", x), contact("data", "y", y)))
    return packet


def mirror_pixels(primary, other, portrait):
    """Sample the two real QEMU scanouts. Reject uniformly blank screens."""
    if len(primary) != 2560*1600*3 or len(other) != 1920*1080*3:
        return False
    first, distinct = None, 0
    for y in range(0,1080,8):
        sy = (2*y+1)*20//27
        for x in range(0,1920,8):
            pixel = (y*1920+x)*3
            rgb = other[pixel:pixel+3]
            if x<96 or x>=1824:
                if rgb != bytes(3):
                    return False
                continue
            sx = (2*(x-96)+1)*20//27
            pos = 3*((sx*1600+1599-sy) if portrait else (sy*2560+sx))
            if rgb != primary[pos:pos+3]:
                return False
            if first is None:
                first = rgb
            distinct += rgb!=first
    return distinct >= 8


def mirror_observation(proc, root, monitor):
    # The private files live only long enough to compare their pixels.
    # Never save a screenshot, rendered text or hash in a diagnostic ZIP.
    portrait = (root/"root/right-up").is_file()
    if not (root/"root/mirror").is_file():
        return

    def pixels(stem, dimensions, **args):
        path = root/(stem+".ppm")
        if path.exists() or path.is_symlink():
            raise RuntimeError("Unexpected capture path")
        try:
            monitor.run("screendump", filename=str(path), **args)
        except RuntimeError as e:
            # An accelerated display can lack a readable QMP surface.
            # A failed observation never proves output or stops the guest.
            desc = str(e).lower()
            reason = next((w for w in ("surface","console","device","permission","format","parameter")
                           if w in desc), "unknown")
            print("RX FAIL hosted mirror capture",stem,reason,file=sys.stderr,flush=True)
            return None
        try:
            with path.open("rb") as f:
                if [f.readline(32).strip() for _ in range(3)] != [b"P6",dimensions,b"255"]:
                    return b""
                return f.read(2560*1600*3+1)
        finally:
            path.unlink()

    for _ in range(6):
        if proc.poll() is not None:
            return
        if b"XNU's run ended" in (root/"serial").read_bytes():
            break
        main = pixels("primary", b"1600 2560" if portrait else b"2560 1600")
        if main is None:
            return
        second = pixels("secondary", b"1920 1080", device="rx-secondary",head=0)
        if second is None:
            return
        if mirror_pixels(main,second,portrait):
            print("RX VERIFIED hosted mirror 1920x1080 samples=32400 orientation="+
                  ("right-up" if portrait else "landscape"), file=sys.stderr,flush=True)
            return True
        time.sleep(1)
    print("RX PENDING hosted mirror nonuniform picture", file=sys.stderr,flush=True)


def exercise_input(proc, root, monitor):
    """Drive only a disposable VM, before launchd, never a login or setup UI."""
    deadline = time.monotonic()+55
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            return
        log = (root/"serial").read_bytes()
        if any(marker in log for marker in (b"hello, launchd", b"BSD root:", b"panic(cpu", b"XNU's run ended")):
            return
        if (b"XnuHID: keyboard up, pointer up" in log and
                b"RX HID direct slots=" in (root/"drivers.log").read_bytes()):
            break
        time.sleep(.04)
    else:
        return
    for packet in (touches(0,"begin",8192,8192), touches(1,"begin",24576,24576),
                   touches(0,"update",9100,9100)+touches(1,"update",23000,23000),
                   touches(1,"end"), touches(0,"end")):
        monitor.run("input-send-event", events=packet)
        time.sleep(.08)
    print("RX SENT hosted direct two-contact sequence", file=sys.stderr, flush=True)


def main():
    root, disk, command = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:]
    if (os.geteuid()==0 or command[0]!="qemu-system-x86_64" or "-S" not in command
            or root.resolve()!=root or root.stat().st_uid!=os.getuid() or disk.resolve()!=disk
            or (disk.name!="target.raw" and disk!=root/"BaseSystem.raw") or not disk.is_file()):
        raise SystemExit("Private lab only")
    if (disk.name=="BaseSystem.raw") != ((root/"root/mode").read_text().strip()=="hosted-recovery"):
        raise SystemExit("Incompatible boot mode")
    proc = subprocess.Popen(command, stderr=subprocess.STDOUT)
    try:
        for _ in range(200):
            if proc.poll() is not None:
                raise RuntimeError("QEMU stopped before validation")
            if (root/"monitor").is_socket():
                try:
                    monitor = Monitor(root)
                    break
                except (ConnectionRefusedError, FileNotFoundError):
                    pass
            time.sleep(0.05)
        else:
            raise RuntimeError("QMP unavailable")
        if monitor.run("query-status").get("running") is not False:
            raise RuntimeError("initial VM state was not paused")
        check_devices(monitor.run("query-block"), disk)
        if disk.name=="BaseSystem.raw":
            # Only one NVMe backing file, the private recovery copy.
            writable = [r["inserted"] for r in monitor.run("query-block")
                        if r.get("inserted",{}).get("drv")=="qcow2"]
            if len(writable)!=1:
                raise ValueError("Unexpected recovery disk")
        print("RX VERIFIED isolated writable overlay",flush=True)
        monitor.run("cont")
        exercise_input(proc, root, monitor)
        exercise_power(proc, root)
        ui = False
        if disk.name=="BaseSystem.raw":
            from hosted.recovery_ui import exercise, suspend
            try:
                ui = exercise(proc,root,monitor)
            except (ImportError,OSError,RuntimeError,ValueError) as err:
                print("RX PENDING recovery screen observation",type(err).__name__,
                      file=sys.stderr,flush=True)
        mirror_observation(proc, root, monitor)
        if disk.name=="BaseSystem.raw" and (root/"root/sleep-test-mode").is_file():
            if not ui or not suspend(proc,root,monitor):
                print("RX FAIL hosted power cycle incomplete",file=sys.stderr,flush=True)
        monitor.stream.close()
        monitor.sock.close()
        return proc.wait()
    except (OSError, KeyError, ValueError, RuntimeError) as e:
        print("RX FAIL private VM observation",type(e).__name__,flush=True)
        return 1
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    sys.exit(main())
