# SPDX-License-Identifier: GPL-2.0-only
"""Non-destructive input checks for the disposable 25G429 recovery image.

Use only the language list and its unoccupied background for pointer
tests. Never press Return, accept a dialog, or run on an installed disk.
"""
import re
import sys
import time
from tools.events import WINDOWSERVER_FAULT


def status(kind):
    print("RX "+kind+" hosted recovery", file=sys.stderr, flush=True)


def frame(root, monitor):
    from PIL import Image
    portrait = (root/"root/right-up").is_file()
    size = (1600,2560) if portrait else (2560,1600)
    path = root/"recovery.ppm"
    if path.is_symlink() or path.exists():
        raise RuntimeError("Unexpected capture path")
    try:
        monitor.run("screendump",filename=str(path))
        with path.open("rb") as stream:
            if ([stream.readline(32).strip() for _ in range(3)] !=
                    [b"P6",b"%d %d"%size,b"255"]):
                return None
            pixels = stream.read(2560*1600*3+1)
            if len(pixels)!=2560*1600*3:
                return None
        img = Image.frombytes("RGB",size,pixels)
        return img.transpose(Image.Transpose.ROTATE_90) if portrait else img
    finally:
        path.unlink(missing_ok=True)


def color_counts(img, bounds):
    area = img.crop(bounds)
    colors = area.getcolors(area.width*area.height)
    blue = sum(n for n,(r,g,b) in colors if b>160 and b>r+80 and b>g+50)
    light = sum(n for n,c in colors if min(c)>180)
    return blue, light


def choice(img):
    """Identify the language panel and exactly one of the first two rows."""
    if img is None or img.size!=(2560,1600):
        return None
    globe, _ = color_counts(img,(1184,320,1376,525))
    _, title = color_counts(img,(1130,540,1430,640))
    if not (8500<globe<17000 and 1500<title<8000):
        return None
    selected = []
    for index,y in enumerate((662,710,758)):
        blue,light = color_counts(img,(1018,y,1542,y+48))
        if not 200<light<3500:
            return None
        if blue>21000:
            selected.append(index)
        elif blue>200:
            return None
    return selected[0] if selected in ([0],[1]) else None


def pointer_move(before,after):
    """Two arrow-sized changes on a stable background, no other white ink."""
    from PIL import ImageChops
    if choice(before)!=0 or choice(after)!=0:
        return False
    def bounds(img):
        return img.crop((0,0,850,650)).convert("L").point(lambda x: 255 if x>190 else 0).getbbox()
    start,end = bounds(before),bounds(after)
    if not start or not end or end[0]<start[2]+8 or end[1]<start[3]+8:
        return False
    delta = ImageChops.difference(before,after)
    for x,y,r,b in (start,end):
        if not (12<=r-x<=36 and 20<=b-y<=48):
            return False
        rect = (x-12,y-12,r+12,b+12)
        if not delta.crop(rect).getbbox():
            return False
        delta.paste((0,0,0),rect)
    return delta.getbbox() is None


def mouse_link(devices):
    """Return a stable identity for the active relative USB pointer."""
    ids = {v["index"] for v in devices if not v["absolute"] and v["name"]=="QEMU HID Mouse"}
    current = [v["index"] for v in devices if v["current"] and v["index"] in ids]
    return ids, current[0] if len(current)==1 else None


def usb_hotplug(root, monitor, after, selected, active):
    """Exercise a new software USB endpoint, then the surviving one."""
    original, first = mouse_link(monitor.run("query-mice"))
    if len(original)!=1 or first is None or not active():
        return after,False
    def shift(delta):
        for _ in range(4):
            monitor.run("input-send-event", events=[
                {"type":"rel","data":{"axis":axis,"value":delta}} for axis in ("x","y")])
            time.sleep(.085)
        time.sleep(.62)
        return selected(0,3)

    name = "rx-usb-check"
    new_cursor = None
    log = root / "serial"
    pos = log.stat().st_size
    monitor.run("device_add", driver="usb-mouse", bus="usb.0", id=name)
    try:
        for _ in range(24):
            time.sleep(.15)
            if not active():
                break
            ids, current = mouse_link(monitor.run("query-mice"))
            if (ids>original and len(ids)==2 and current in ids-original and
                    b"input: QEMU QEMU USB Mouse" in log.read_bytes()[pos:]):
                time.sleep(.5)
                # Relative acceleration can push a newly enumerated mouse
                # beyond the top-left edge. Move into the empty area first.
                new_cursor = shift(12)
                break
    finally:
        pos = log.stat().st_size
        monitor.run("device_del", id=name)
    for _ in range(24):
        time.sleep(.15)
        if not active():
            break
        if (mouse_link(monitor.run("query-mice"))==(original,first) and
                b"USB disconnect" in log.read_bytes()[pos:]):
            time.sleep(.5)
            if new_cursor is None:
                break
            restored = shift(-12)
            matched = pointer_move(after,new_cursor) and pointer_move(restored,new_cursor)
            return restored,matched
    return selected(0,3),False


def direct_touch(monitor,portrait,x,y):
    """Convert a logical point to a tap on the actual panel orientation."""
    from hosted.overlay import touches
    if (x,y) not in ((324,246),(1096,734)):
        raise ValueError("Outside the two recovery test points")
    u,v = round(32767*x/2559),round(32767*y/1599)
    if portrait:
        u,v=32767-v,u
    monitor.run("input-send-event", events=touches(0,"begin",u,v))
    try:
        time.sleep(.12)
    finally:
        monitor.run("input-send-event",events=touches(0,"end"))
    time.sleep(.55)


def allowed(log):
    return (log.count(b"RX BOOT ")==1 and b"RX BOOT hosted-recovery AMD cpus=24" in log and
            b"RX VERIFIED isolated BaseSystem geometry" in log and
            b"Successfully spawned WindowServer[" in log and
            b"unambiguous mouse: 1, unambiguous keyboard: 1" in log and
            re.search(rb"Language Chooser\[\d+\]: show choice window",log) is not None and
        not re.search(WINDOWSERVER_FAULT.encode("ascii"),log) and
        not any(s in log for s in (b"panic(cpu",b"XNU's run ended",b"startingInNormalOS=YES")))


def exercise(proc,root,monitor):
    if (root/"root/mode").read_text().strip()!="hosted-recovery" or not (root/"BaseSystem.raw").is_file():
        return
    deadline = time.monotonic()+130
    def active():
        return proc.poll() is None and allowed((root/"serial").read_bytes())
    def selected(index,seconds):
        until = time.monotonic()+seconds
        while time.monotonic()<until and active():
            img = frame(root,monitor)
            if choice(img)==index:
                return img
            time.sleep(.6)
        return None
    while time.monotonic()<deadline and proc.poll() is None:
        data = (root/"serial").read_bytes()
        if b"XNU's run ended" in data or b"panic(cpu" in data:
            return
        if allowed(data):
            break
        time.sleep(.5)
    else:
        return
    # InstallAssistant can keep the progress screen on top for a minute
    # after showing the window. Wait for the actual scanout.
    if selected(0,95) is None:
        status("PENDING language panel")
        return
    status("VERIFIED language panel")
    for key,row in (("down",1),("up",0)):
        if not active():
            return
        monitor.run("send-key",keys=[{"type":"qcode","data":key}],**{"hold-time":65})
        time.sleep(.6)
        if selected(row,5) is None:
            status("PENDING arrow keys")
            return
    status("VERIFIED arrow keys")
    # The language panel fades in. Establish a still reference before
    # comparing the entire surface outside the cursor rectangles.
    from PIL import ImageChops
    before = selected(0,3)
    if before is None:
        return
    for _ in range(12):
        time.sleep(.55)
        still = selected(0,2)
        if still is None:
            return False
        if ImageChops.difference(before,still).getbbox() is None:
            break
        before = still
    else:
        status("PENDING stable language panel")
        return False
    # The first movement can also reveal a cursor hidden by typing.
    # Require two distinct cursor positions and an unchanged background.
    for attempt in range(3):
        for _ in range(4):
            monitor.run("input-send-event", events=[
                {"type":"rel","data":{"axis":axis,"value":12}} for axis in ("x","y")])
            time.sleep(.085)
        time.sleep(.65)
        after = selected(0,4)
        if pointer_move(before,after):
            status("VERIFIED pointer motion")
            break
        if after is None:
            return False
        before = after
    else:
        status("PENDING pointer motion")
        return False
    if (root/"drivers.log").is_file() and active():
        after, plugged = usb_hotplug(root,monitor,after,selected,active)
        status("VERIFIED USB hotplug" if plugged else "PENDING USB hotplug")
        if after is None or not active():
            return False
    portrait = (root/"root/right-up").is_file()
    direct_touch(monitor,portrait,324,246)
    moved = selected(0,4)
    if pointer_move(after,moved):
        box=moved.crop((0,0,850,650)).convert("L").point(lambda x: 255 if x>190 else 0).getbbox()
        if box and abs(box[0]-324)<=6 and abs(box[1]-246)<=6:
            status("VERIFIED absolute touch")
    # Only tap a selectable row, never a button. Restore the first row.
    if moved is not None and active():
        direct_touch(monitor,portrait,1096,734)
        if selected(1,2) is not None:
            monitor.run("send-key",keys=[dict(type="qcode",data="up")])
            if selected(0,3) is not None:
                status("VERIFIED touch selection")
        else:
            status("PENDING touch selection")
    return selected(0,2) is not None


def suspend(proc,root,monitor):
    """QMP driving the guest ACPI buttons only. Check the same UI after wake."""
    from vm.battery import telemetry
    from hosted.overlay import mirror_observation
    if ((root/"root/mode").read_text().strip()!="hosted-recovery" or
            monitor.run("query-name").get("name")!="ryxunx | Tahoe Recovery | Linux + XNU | no installed disk"):
        raise RuntimeError("Wrong target for power stimulus")
    mode = (root/"root/sleep-test-mode").read_text().strip()
    if mode not in ("s2idle","deep","both"):
        raise ValueError("Unknown VM sleep test")
    order = ("s2idle","deep") if mode=="both" else (mode,)
    position = 0

    def expect(marker,seconds=12):
        nonlocal position
        deadline = time.monotonic()+seconds
        while proc.poll() is None and time.monotonic()<deadline:
            log = (root/"serial").read_bytes()
            if not allowed(log) or b"RX FAIL hosted suspend" in log:
                return False
            match = log.find(marker.encode(),position)
            if match>=0:
                position=match+len(marker)
                return True
            time.sleep(.12)
        return False

    def awake(index):
        for _ in range(18):
            if proc.poll() is not None or not allowed((root/"serial").read_bytes()):
                return False
            if choice(frame(root,monitor))==index:
                return True
            time.sleep(.5)
        return False

    for kind in order:
        if not (expect("RX PM armed "+kind) and expect("RX PM waiting for ACPI button")
                and awake(0) and monitor.run("query-status").get("status")=="running"):
            return False
        monitor.run("system_powerdown")
        if not (expect("RX PM requested "+kind) and expect("RX PM parked cpus=")):
            return False
        if kind=="deep":
            deadline=time.monotonic()+20
            while monitor.run("query-status").get("status")!="suspended":
                if time.monotonic()>=deadline:
                    return False
                time.sleep(.1)
            time.sleep(4)
            monitor.run("system_wakeup")
        else:
            time.sleep(7)
            if monitor.run("query-status").get("status")!="running":
                return False
            monitor.run("system_powerdown")
        print("RX PM sent wake "+kind,file=sys.stderr,flush=True)
        if not (expect("RX PM released cpus=",25) and
                expect("RX PM resumed "+kind+" count=1 devices=present")):
            return False
        # The guest can arm the next ACPI button while the independent
        # charge/discharge observations below are still in flight.
        next_cycle = position
        # Confirm an actual power-source update through XNU and fresh
        # WindowServer paints, not a cached framebuffer after resume.
        for charge,needle in ((True,"XnuBattery: AC, 76%"), (False,"XnuBattery: Battery, 75%")):
            telemetry(root/"qemu.power", charge)
            if not expect(needle,12):
                return False
        if not awake(0):
            return False
        for key,row in (("down",1),("up",0)):
            monitor.run("send-key",keys=[dict(type="qcode",data=key)])
            if not awake(row):
                return False
        print("RX VERIFIED hosted resume "+kind+" windowserver=1 power=1",file=sys.stderr,flush=True)
        if (root/"root/mirror").is_file() and not mirror_observation(proc,root,monitor):
            return False
        position = next_cycle
    return True
