# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic fixtures only. The checks must not inspect a personal desktop."""
import unittest
from unittest.mock import patch
from pathlib import Path
import tempfile

from hosted import recovery_ui as ui
from tools.events import classify

try:
    from PIL import Image
except ImportError:
    Image = None

GOOD = b"""RX BOOT hosted-recovery AMD cpus=24
RX VERIFIED isolated BaseSystem geometry
Successfully spawned WindowServer[90]
unambiguous mouse: 1, unambiguous keyboard: 1
Language Chooser[130]: show choice window
"""


class Scope(unittest.TestCase):
    def test_stop_input_after_compositor_fault(self):
        self.assertFalse(ui.allowed(GOOD+b"(system/com.apple.WindowServer [90]) <Notice>: exited due to SIGABRT"))

    def test_rejoin_requires_two_associations_and_two_exchanges(self):
        from tools.events import _wifi_rejoined
        channel = "[  1.00] xnu: XnuWiFi: "
        joined = (channel+"macOS joins a network\n"+
                  channel+"the join is over: status 0, reason 0, 0x0\n")
        switches = channel+"macOS turns Wi-Fi off\n"+channel+"macOS turns Wi-Fi on\n"
        exchange = ("RX VERIFIED hosted WPA2 peer authorized\n"
                    "RX VERIFIED hosted WPA2 ARP and ICMP replies=3\n")
        down = "RX LINK hosted WPA2 peer disconnected\n"
        trial = joined+switches+joined+exchange+down+exchange
        self.assertTrue(_wifi_rejoined(trial))
        for bad in (trial.replace(switches,""),trial.replace(down,""),
                    trial.replace("status 0","status 1",1),trial.replace(exchange,"",1),
                    trial.replace("replies=3","replies=2",1),trial.replace(joined,"",1)):
            self.assertFalse(_wifi_rejoined(bad))

    def test_suspend_requires_park_resume_and_paints_in_order(self):
        from tools.events import _resumed
        trial = """start
[ 99.0] RX PM requested s2idle
[ 100.001] RX PM parked cpus=4 io=idle storage=flushed round=1
[ 100.011] RX PM clock cpu=0 tsc_ms=-92000 boottime_ms=5122
[ 100.012] RX PM clock cpu=1 tsc_ms=-92000 boottime_ms=5122
[ 100.013] RX PM clock cpu=2 tsc_ms=-92000 boottime_ms=5122
[ 100.014] RX PM clock cpu=3 tsc_ms=-92000 boottime_ms=5122
[ 100.020] RX PM clock restored round=1
[ 100.022] RX PM released cpus=4 round=1
[ 100.035] RX PM resumed s2idle count=1 devices=present
[ 102.0] xnu: XnuBattery: AC, 76%
[ 103.0] xnu: XnuBattery: Battery, 75%
RX PM sent wake s2idle
RX VERIFIED hosted resume s2idle windowserver=1 power=1
"""
        self.assertTrue(_resumed(trial,"s2idle"))
        self.assertFalse(_resumed(trial,"deep"))
        self.assertTrue(_resumed(trial.replace("s2idle","deep"),"deep"))
        for bad in (trial+trial, trial+"panic(cpu 3\n",trial.replace("released cpus=4","released cpus=1"),
                    trial.replace("clock restored round=1","clock restored round=2"),
                    trial.replace("clock restored","clock failed"),
                    trial.replace("clock cpu=3","clock cpu=1"),
                    trial.replace("clock cpu=2","missing cpu=2"),
                    trial.replace("count=1","count=0"),trial.replace("round=1","round=2",1),
                    trial.replace("windowserver=1","windowserver=0"),trial.replace("AC, 76%","AC, 75%")):
            self.assertFalse(_resumed(bad,"s2idle"))

    def test_only_the_disposable_recovery(self):
        self.assertTrue(ui.allowed(GOOD))
        for bad in (GOOD+GOOD, GOOD+b"startingInNormalOS=YES", GOOD+b"panic(cpu",
                    GOOD+b"XNU's run ended", GOOD.replace(b"hosted-recovery", b"tahoe-hosted"),
                    GOOD.replace(b"mouse: 1", b"mouse: 0"), GOOD.replace(b"show choice window", b"")):
            self.assertFalse(ui.allowed(bad))

    def test_no_command_on_wrong_media(self):
        from unittest.mock import Mock
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            (root/"root").mkdir()
            (root/"root/mode").write_text("tahoe-hosted")
            (root/"BaseSystem.raw").touch()
            monitor=Mock()
            ui.exercise(Mock(),root,monitor)
            monitor.run.assert_not_called()

    def test_diagnostics_allowlist(self):
        data = ("RX VERIFIED language panel hosted recovery\n"
                "RX VERIFIED arrow keys hosted recovery\n"
                "RX VERIFIED pointer motion hosted recovery\n"
                "RX PENDING pointer motion hosted recovery\n"
                "RX PENDING USB hotplug hosted recovery\n"
                "RX VERIFIED USB hotplug hosted recovery\n"
                "[   2.123] xnu: Kext com.apple.filesystems.tmpfs not found for load\n"
                "RX HCI relayed LE advertising report to FKI\n"
                "RX VERIFIED hosted WPA2 ARP and ICMP replies=3\n")
        events = classify(data)["counts"]
        for key in ("hosted.recovery_panel","hosted.recovery_keys","hosted.recovery_pointer",
                    "hosted.recovery_tmpfs_error","hosted.hci_report","hosted.wifi_echo",
                    "hosted.usb_hotplug"):
            self.assertEqual(events.get(key),1,key)


@unittest.skipUnless(Image, "Pillow is available inside the WSL lab")
class Display(unittest.TestCase):
    @staticmethod
    def panel(row=0,x=20,y=20):
        screen = Image.new("RGB",(2560,1600),(25,25,25))
        screen.paste((0,120,250),(1200,365,1320,470))
        screen.paste((220,220,220),(1160,552,1360,572))
        for i in range(3):
            top = 662+i*48
            if row==i:
                screen.paste((0,95,218),(1018,top,1542,top+48))
            screen.paste((245,245,245),(1200,top+12,1270,top+26))
        screen.paste((230,230,230),(x,y,x+20,y+30))
        return screen

    def test_usb_roundtrip(self):
        from unittest.mock import Mock
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            serial = root / "serial"
            serial.write_bytes(b"old USB disconnect\n")
            monitor = Mock()
            attached = False
            def respond(command, **kwargs):
                nonlocal attached
                if command=="query-mice":
                    return [dict(name="QEMU HID Mouse", index=i, current=i==int(attached),
                                 absolute=False) for i in range(1+int(attached))]
                if command in ("device_add", "device_del"):
                    self.assertEqual(kwargs["id"], "rx-usb-check")
                    attached = command=="device_add"
                    with serial.open("ab") as log:
                        log.write(b"input: QEMU QEMU USB Mouse\n" if attached else b"USB disconnect\n")
                else:
                    self.assertEqual(command, "input-send-event")
                    self.assertEqual(len(kwargs["events"]),2)
                    for e in kwargs["events"]:
                        self.assertEqual(e["type"], "rel")
                        self.assertEqual(e["data"]["value"], 12 if attached else -12)
            monitor.run.side_effect = respond
            still = self.panel(x=124,y=122)
            with patch.object(ui.time,"sleep"):
                selected = Mock(side_effect=[self.panel(x=205,y=201),still])
                frame,ok=ui.usb_hotplug(root,monitor,still,selected,lambda:True)
                self.assertIs(frame,still)
                self.assertTrue(ok)
                self.assertFalse(attached)
                selected = Mock(side_effect=[still,still])
                self.assertFalse(ui.usb_hotplug(root,monitor,still,selected,lambda:True)[1])
                self.assertFalse(attached)
                with self.assertRaises(RuntimeError):
                    ui.usb_hotplug(root,monitor,still,Mock(side_effect=RuntimeError),lambda:True)
                self.assertFalse(attached)

    def test_stable_screen(self):
        screen = self.panel()
        self.assertEqual(ui.choice(screen),0)
        self.assertEqual(ui.choice(self.panel(1)),1)
        for bad in (None, Image.new("RGB",(2560,1600)), self.panel(2), self.panel(None)):
            self.assertIsNone(ui.choice(bad))
        self.assertFalse(ui.pointer_move(screen, screen))
        moved = self.panel(0,88,94)
        self.assertTrue(ui.pointer_move(screen,moved))
        moved.putpixel((2030,1380),(0,0,0))
        self.assertFalse(ui.pointer_move(screen,moved))

    def test_matching_keys_without_click_or_confirmation(self):
        from unittest.mock import Mock
        proc, monitor = Mock(), Mock()
        proc.poll.return_value = None
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            (root/"root").mkdir()
            (root/"root/mode").write_text("hosted-recovery")
            (root/"BaseSystem.raw").touch()
            (root/"serial").write_bytes(GOOD)
            panel=self.panel()
            touch=self.panel(0,324,246)
            fading=panel.copy()
            fading.putpixel((1450,1260),(12,12,12))
            with patch.object(ui,"frame",side_effect=(panel,self.panel(1),panel,fading,panel,panel,self.panel(0,105,85),
                                                     touch,self.panel(1),panel,panel)), \
                    patch.object(ui.time,"sleep"), patch.object(ui,"status") as status:
                self.assertTrue(ui.exercise(proc,root,monitor))
                for event in ("pointer motion","absolute touch","touch selection"):
                    status.assert_any_call("VERIFIED "+event)
        keys=[]
        for args,kwargs in monitor.run.call_args_list:
            if args==("send-key",):
                keys+= [k["data"] for k in kwargs["keys"]]
            else:
                self.assertEqual(args,("input-send-event",))
                self.assertTrue(all(e["type"] in ("rel","mtt") for e in kwargs["events"]))
        self.assertEqual(keys,["down","up","up"])
