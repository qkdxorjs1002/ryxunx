# SPDX-License-Identifier: GPL-2.0-only
import contextlib
from datetime import datetime
import io
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
import collect as c
from events import classify

CANARIES = ["TEST_PRIVATE_NAME", "8A:09:C4:04:01:B1", "192.0.2.8", "SecretSSID", "TOKEN_PRIVATE",
            "3bd2de50-374c-49ed-bcf5-1fd81c2c2139", "0xffff12345678abff", "sëcret@invalid.example"]
PRIVATE = " ".join(CANARIES)


def no_tools(*args, **kwargs):
    return "tool-missing", ""


def check_clear(test, output):
    for private in CANARIES:
        test.assertNotIn(private.casefold(), output.casefold())


class TestReport(unittest.TestCase):
    def test_hosted_redaction_and_scope(self):
        self.add("tahoe-hosted.log", "\n".join((
            "RX VERIFIED isolated writable overlay",
            "RX BOOT tahoe-hosted AMD cpus=24",
            "[    1.234566] fki: x86_64 host, caps "+PRIVATE,
            "[    1.234567] xnu: authenticate_root_hash:1: disk1s4 successfully validated on-disk root hash",
            "[    1.234568] xnu: XnuWiFi: Linux's radio: 38 channels, "+PRIVATE,
            "[    1.234569] xnu: XnuHID: digitizer ("+PRIVATE+"): IOHIDInterface > IOHIDEventDriver",
            "[    1.234570] xnu: RX LOCK unix=488 count=2 rc=0",
            "[    1.234571] xnu: RX LOCK debug offset=43212092 mode=-1",
            "[    1.234572] xnu: Waiting for DSMOS...",
            "RX VERIFIED hosted KMS 2560x1600 143986 mHz",
            "RX VERIFIED hosted trial metadata unchanged",
        )))
        self.add("hosted-cpu.log", "RX PASS hosted CPU=23 worlds=90 user=70 syscalls=60 errors=0")
        self.add("boot/intel-kvm-ovmf-sample-02.log", "Successfully spawned WindowServer[123] "+PRIVATE)
        rows = {row["source"]:row for row in c.test_logs(self.base)}
        row = rows["tahoe-hosted"]
        for key in ("hosted.linux","hosted.touch","hosted.apfs","hosted.wifi","xnu.dsmos_wait"):
            self.assertEqual(row["counts"].get(key), 1, key)
        self.assertEqual(row["measurements"]["hosted_kms_millihz"],143986)
        self.assertEqual(row["first_issue"]["event"],"hosted.rename_error")
        self.assertEqual(row["boot"]["failure"],"collection")
        self.assertFalse(row["boot"]["windowserver_spawn"])
        self.assertNotIn("xnu.windowserver",row["counts"])
        self.assertEqual(rows["hosted-cpu"]["counts"],{"hosted.cpu":1})
        self.assertEqual(rows["installed-sample-intel"]["counts"],{"xnu.windowserver":1})
        content = json.dumps(rows,ensure_ascii=False)
        check_clear(self,content)
        self.assertNotIn("43212092",content)
        with patch.object(c,"MAX_LOG",360):
            self.assertNotIn("boot",c.from_file(self.base/"tahoe-hosted.log","tahoe-hosted"))

    def test_venus_raster_and_mapping_stay_separate(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder/"venus-vm.raster.A.log").write_text("RX PASS Venus Radeon 890M raster x3\n")
            (folder/"venus-vm.mapped.B.log").write_text(
                "FAIL vkAllocateMemory(" + PRIVATE + ") = -2\nRX FAIL Venus guest\n", encoding="utf8")
            items = {r["source"]: r for r in c.test_logs(folder)}
            check_clear(self, json.dumps(items, ensure_ascii=False))
            self.assertEqual(items["venus-vm-raster"]["counts"], {"venus.raster": 1})
            self.assertEqual(items["venus-vm-mapped"]["first_issue"]["event"], "venus.allocate_error")
            self.assertNotIn("venus.mapped", items["venus-vm-mapped"]["counts"])

    def setUp(self):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.base = Path(td.name)

    def add(self, name, text):
        p = self.base/name
        p.parent.mkdir(exist_ok=True, parents=True)
        p.write_text(text+"\n",encoding="utf8")
        return p

    def test_linux_mixed(self):
        for name, text in {
            "sys/class/dmi/id/product_name":"ryxunx-fki-test",
            "sys/class/dmi/id/product_serial":PRIVATE,
            "proc/cpuinfo":"GenuineIntel\n"+PRIVATE,
            "sys/class/drm/card0-HDMI-A-1/status":"connected",
            "sys/class/drm/card0-HDMI-A-1/modes":"1920x1080\n2560x1600\n"+PRIVATE,
            "sys/class/drm/card1-SecretSSID-1/status":PRIVATE,
            "sys/class/net/SecretSSID/type":"1",
            "sys/class/net/SecretSSID/wireless/canary":PRIVATE,
            "sys/class/net/SecretSSID/address":PRIVATE,
            "sys/class/net/SecretSSID/operstate":"up",
            "sys/class/net/SecretSSID/carrier":"1",
            "sys/class/rfkill/rfkill2/type":"wlan",
            "sys/class/rfkill/rfkill2/soft":"1",
            "sys/class/input/input1/capabilities/abs":format(3<<53,"x"),
            "sys/class/input/input1/properties":"2",
            "sys/class/power_supply/BAT0/type":"Battery",
            "sys/class/power_supply/BAT0/serial_number":PRIVATE,
            "sys/class/power_supply/BAT0/status":PRIVATE,
            "sys/class/power_supply/BAT0/capacity":"75",
            "sys/bus/pci/devices/any/vendor":"0x1002",
            "sys/bus/pci/devices/any/device":"0x150e",
            "sys/power/mem_sleep":"s2idle [deep]",
            "sys/fs/pstore/dmesg-ramoops-0":"panic(cpu 0): "+PRIVATE,
        }.items():
            self.add(name,text)
        host, logs = {}, []
        c.linux(host,logs,self.base,no_tools)
        check_clear(self,json.dumps([host,logs],ensure_ascii=False))
        self.assertEqual(host["screens"][0]["advertised_modes"],["1920x1080","2560x1600"])
        self.assertEqual(host["touch"]["direct"],1)
        self.assertEqual(host["power"]["sleep_selected"],"deep")
        self.assertEqual(host["power"]["supplies"][0]["capacity"],75)
        self.assertIsNone(host["power"]["supplies"][0]["status"])
        self.assertEqual(host["net"][0]["kind"],"wifi")
        self.assertEqual(host["radio"][0]["soft_block"],1)
        self.assertEqual(host["pci"][0]["kind"],"gpu")
        self.assertIn("kernel.panic", logs[-1]["counts"])
        self.assertEqual(logs[1]["status"],"tool-missing")

    def test_missing_device_and_permissions(self):
        host,logs={},[]
        c.linux(host,logs,self.base,no_tools)
        self.assertEqual(host["power"]["supplies"],[])
        self.assertEqual(host["screens"],[])
        self.assertEqual(c.from_file(self.base/"missing","manual")["status"],"missing")
        p=self.add("protected.log",PRIVATE)
        with patch.object(c.os,"open",side_effect=PermissionError(PRIVATE)):
            row=c.from_file(p,"manual")
        self.assertEqual(row["status"],"permission-denied")
        check_clear(self,str(row))

    def test_busybox_journal_fallback(self):
        def run(args,**kwargs):
            if args==["dmesg"]:
                return "ok","amdgpu ring timeout " + PRIVATE
            return "unavailable",""
        host,logs={},[]
        c.linux(host,logs,self.base,run)
        self.assertEqual(logs[0]["source"],"dmesg-current")
        self.assertEqual(logs[0]["first_issue"],{"line":1,"event":"linux.gpu_error"})
        self.assertEqual(logs[1]["status"],"unavailable")
        check_clear(self,str(logs))

    def test_win_inventory(self):
        fake = dict(model=True, width=1600,height=2560,hz=144,capacity=135,
                    devices=[{"key":"8086:2725","code":10,"name":PRIVATE},
                             {"key":PRIVATE,"code":0}, {"key":"8086:2725","code":10}])
        host={}
        with patch.object(c,"windows_mode",return_value=None):
            c.windows(host,lambda *a,**k:("ok", json.dumps(fake)))
            self.assertEqual(host["wmi_scanout"]["hz"],144)
            self.assertIsNone(host["power"]["capacity"])
            self.assertEqual(host["devices"],[{"device":"8086:2725","kind":"wifi","config_error":10}])
            check_clear(self,str(host))
            c.windows(host,lambda *a,**k:("ok","not-json"))
            self.assertEqual(host["inventory"],"malformed")
        self.assertIsNone(c.windows_lab(lambda *a,**k:("ok","/home/../../confidential")))

    def test_mac_inventory(self):
        profiler = {"SPDisplaysDataType":[{"spdisplays_metal":"available","serial":PRIVATE,
            "spdisplays_ndrvs":[{"_spdisplays_pixels":"2560 x 1600",
                               "_spdisplays_resolution":"2560 x 1600 @ 144 Hz","name":PRIVATE}]}]}
        def run(args,**kwargs):
            return "ok", {"ps":"/sbin/launchd\n/System/WindowServer\n/Applications/Finder\n"+PRIVATE,
                          "pmset":"Battery Power\t82%; "+PRIVATE,
                          "system_profiler":json.dumps(profiler)}[args[0]]
        host={}
        c.darwin(host,[],run)
        self.assertIn("WindowServer",host["running"])
        self.assertNotIn("Dock",host["running"])
        self.assertEqual(host["screens"][0]["hz"],144.0)
        self.assertEqual(host["power"]["capacity"],82)
        check_clear(self,str(host))

    def test_failure_context(self):
        raw = "\r\r\n".join(["Darwin Kernel Version 25.6.0 "+PRIVATE, "AppleNVMe Assert failed: "+PRIVATE,
                "Successfully spawned WindowServer[90]", "busy timeout[0], (240s): 'AppleACPICPU'",
                "panic(cpu 0): Unsupported CPU "+PRIVATE])
        ev=classify(raw)
        self.assertEqual(ev["first_issue"],{"event":"xnu.nvme_error","line":2})
        for name in ("xnu.darwin","xnu.windowserver","xnu.acpi_timeout","kernel.panic","cpu.unsupported"):
            self.assertIn(name, ev["counts"])
        for name in ("test.recovery_screen","mac.finder_dock","linux.storage_error"):
            self.assertNotIn(name,ev["counts"])
        check_clear(self,str(ev))

    def test_gpu_bridge_is_distinct_from_native_metal(self):
        ev = classify("RX PASS libxnu_m2v AIR Radeon 890M 3x1048576\nRX FAIL bridge " + PRIVATE)
        self.assertIn("gpu.air_compute",ev["counts"])
        self.assertEqual(ev["first_issue"],{"line":2,"event":"gpu.air_error"})
        self.assertNotIn("mac.metal_correct",ev["counts"])
        check_clear(self,str(ev))

    def test_native_and_translated_raster_are_distinct(self):
        result = classify("RX PASS libxnu_m2v BGRA8 Radeon 890M 3x4096000\n"
                          "RX PASS Radeon scanout=2560x1600 BGRA8\n"
                          "RX PASS Radeon mirror=1920x1080 BGRA8")
        self.assertEqual(result["counts"], {"gpu.air_raster":1, "gpu.air_scanout":1,
                                           "gpu.air_mirror":1})
        result = classify("RX_MAC raster pass=1 pixels=4096000 wrong=1\n"
                          "RX_MAC raster BGRA8 2560x1600 x3 verified")
        self.assertEqual(result["counts"], {"mac.raster_error":1,"mac.raster":1})
        self.assertEqual(result["first_issue"]["event"], "mac.raster_error")

    def test_verified_live_charger_and_darwin_sample(self):
        ac = "RX PASS Darwin battery ac=1 level=76 capacity=3172 full=4174 current=1046 source=energy"
        dc = "RX PASS Darwin battery ac=0 level=75 capacity=3130 full=4174 current=-632 source=energy"
        evidence = classify("\n".join((
            "RX PASS live charger=1", ac, "RX PASS live charger=0", dc,
            "RX CHECK live charger=1", "RX PASS live charger=1 " + PRIVATE,
            "RX PASS live charger=2", ac.replace("1046", "-1046"), dc+" "+PRIVATE,
            "ryxunx: battery refresh failed (-71) " + PRIVATE)))
        self.assertEqual(evidence["counts"], {"linux.live_charger":2, "linux.darwin_battery":2,
                                              "linux.power_refresh_error":1})
        self.assertNotIn(PRIVATE, str(evidence))

    def test_darwin_cpu_and_clock_checks(self):
        result = classify(
            "RX PASS Darwin machine cpus=24 slots=32 mask=832 ns=999999999 "
            "ticks=1996000000 checks=28 wake=2\n"
            "ryxunx: CPU validation failed " + PRIVATE)
        self.assertEqual(result["counts"], {"linux.xnu_machine":1,"linux.xnu_machine_error":1})
        self.assertEqual(result["measurements"], {"darwin_cpu_slots":32,"darwin_opmask":832,
                                                  "darwin_one_second_ns":999999999})
        self.assertNotIn(PRIVATE, str(result))

    def test_switch_totals_are_consistent_and_private_across_reload(self):
        phase = "RX PASS Darwin threads phase="
        boot = phase + "boot jobs=25 waits=336 switches=722"
        report = classify("\n".join((boot, phase + "resume1 jobs=49 waits=672 switches=1442",
            phase + "network jobs=49 waits=672 switches=1443", boot+" "+PRIVATE,
            phase + "network jobs=100000000 waits=1 switches=200000002", boot)))
        self.assertEqual(report["counts"], {"linux.darwin_threads": 3})
        self.assertEqual(report["measurements"], {"darwin_thread_switches": 1442,
                         "darwin_thread_jobs": 49, "darwin_thread_waits": 672})
        self.assertNotIn(PRIVATE, str(report))

    def test_per_cpu_roundtrips_hide_addresses(self):
        good = "RX PASS Darwin GS cpus=24 checks=28 traps=24 visits=12851 wake=2"
        event = classify("\n".join((good,good.replace("traps=24","traps=0"),good+" "+PRIVATE)))
        self.assertEqual(event["counts"], {"linux.darwin_gs":1})
        self.assertNotIn(PRIVATE,str(event))
        evidence = classify("RX PASS FKI NMI private-GS Linux-GS private-GS\n" +
                            "ryxunx: NMI probe failed sent=1 ack=0 "+PRIVATE)
        self.assertEqual(evidence["counts"], {"linux.nmi_roundtrip":1,"linux.nmi_error":1})
        self.assertNotIn(PRIVATE,str(evidence))

    def test_clean_system_appkit_and_metal(self):
        ui = "RX_TAHOE desktop displays=1 finder=1 dock=1 windows=3 resizes=9 controls=9"
        gpu = "RX_TAHOE metal blits=3 bytes=147456 failed_passes=0"
        events = classify("\n".join([ui,gpu,ui.replace("finder=1","finder=0"),ui+" "+PRIVATE,
                                    "RX_TAHOE metal unavailable",gpu[:-1]+"1"]))
        self.assertEqual(events["counts"], {"mac.native_ui":1,"mac.native_blit":1,
            "mac.native_ui_error":1,"mac.native_blit_error":2})
        self.assertNotIn(PRIVATE,str(events))

    def test_monitor_copy_is_not_a_second_panic(self):
        panic = 'panic(cpu 0 caller 0x1234): Unable to find driver for this platform: "ACPI". @IOPlatformExpert.cpp:2365'
        for lines,count in (([panic,"XNU | "+panic],1),(["XNU | "+panic],1),([panic,panic],2)):
            events = classify("\r\n".join(lines))
            self.assertEqual(events["counts"], {"kernel.panic":count,"xnu.platform_driver_error":count})
            self.assertNotIn("0x1234",str(events))

    def test_diskless_acpi_and_routed_frames(self):
        event = classify("\n".join((
            "RX PASS Darwin network WPA2 tx=11 rx=7 loss=0",
            "RX PASS Darwin network e1000e tx=8 rx=7 loss=0",
            "RX PASS Darwin network e1000e tx=8 rx=5 loss=0",
            "RX PASS Q35 MADT enabled=24 ioapics=1",
            'panic(cpu 0 caller 0x123456): Unable to find driver for this platform: "ACPI". @IOPlatformExpert.cpp:2365',
            "RX Q35 MADT cpus=24 ioapics=1",
            "RX Q35 CPU running=1 expected=24",
            "RX Q35 CPU running=4 expected=4",
            "ryxunx: Darwin frame transaction failed (-71) "+PRIVATE)))
        for name in ("linux.darwin_wifi","linux.darwin_lan","linux.madt","linux.darwin_frame_error",
                     "kernel.panic","xnu.platform_driver_error","xnu.q35_madt","xnu.q35_online"):
            self.assertEqual(event["counts"].get(name),1,name)
        self.assertNotIn("0x123456",str(event))
        self.assertNotIn(PRIVATE,str(event))

    def test_installation_phases_do_not_imply_a_desktop(self):
        report = classify("\n".join((
            "RX original console 0000000000000000",
            "RX original Q35 Data Hub 0000000000000000",
            "RX original verified APFS Preboot, starting boot.efi 0000000000000000",
            "#[EB|LOG:HANDOFF TO XNU] _",
            "imageboot_setup_new: successfully authenticated /macOS Install Data/BaseSystem.dmg",
            "Mac OSInstaller[187]: Storage system check exit code is 0.",
            "Mac Language Chooser[181]: Child process exited 11",
            "(pid/54/com.apple.MobileSoftwareUpdate.UpdateBrainService [236]) <Notice>: "
            "xpcproxy exited due to OS_REASON_CODESIGNING | Launch Constraint Violation " + PRIVATE,
            "Mac OSInstaller[187]: Operation: Install Mobile Software Update failed, " + PRIVATE,
            "RX original Q35 Data Hub 800000000000000E",
            "Mac Language Chooser[181]: Child process exited 0")))
        expected = ("efi.console", "efi.datahub", "efi.apfs_loaded", "efi.handoff",
                    "installer.root_verified", "installer.storage_verified", "installer.signal_error",
                    "installer.constraint_error", "installer.update_error")
        self.assertEqual(report["counts"], dict.fromkeys(expected, 1))
        self.assertEqual(report["first_issue"], {"event":"installer.signal_error", "line":7})
        self.assertNotIn(PRIVATE, str(report))

    def test_trust_and_efi_failure_reasons(self):
        for name, line in (("xnu.image4_error", "image4 interface not available @kern_trustcache.c:584"),
                           ("xnu.amfi_error", "amfi interface not available @kern_trustcache.c:589"),
                           ("efi.console_error", "#[EB.B.MN|!] Err(0xE) <- EB.G.ICM"),
                           ("efi.loader_error", "RX original stopped 8000000000000015")):
            self.assertEqual(classify(line)["first_issue"]["event"], name)
        panic = classify("panic(cpu 0 caller 0x1234): image4 interface not available @kern_trustcache.c:584")
        self.assertEqual(panic["counts"], {"kernel.panic":1, "xnu.image4_error":1})

    def test_bounded_ble_and_smc_events(self):
        good="RX PASS Darwin XnuChan BLE GATT reads=6 events=14 fragments=2 disconnects=2"
        result=classify("\n".join((
            good,good.replace("14","13"),good+PRIVATE,
            "RX PASS Darwin XnuChan malformed packet, exclusive open and early disconnect",
            "Waiting for DSMOS...",
            "DSMOS: SMC returned incorrect key "+PRIVATE,
            "ryxunx: ATT exchange failed op=2 rc=-71 "+PRIVATE)))
        self.assertEqual(result["counts"],{
            "linux.darwin_ble":1,"linux.darwin_ble_recovery":1,
            "xnu.dsmos_wait":1,"xnu.dsmos_smc_error":1,"linux.darwin_ble_error":1})
        self.assertEqual(result["first_issue"]["event"],"xnu.dsmos_smc_error")
        self.assertNotIn(PRIVATE,str(result))

    def test_venus_fki_is_not_a_macos_gpu_test(self):
        native="RX PASS Darwin Venus submission calls=9 bytes=300 raster=4194304 control=4194303"
        shader="RX PASS Darwin Venus MSL calls=10 bytes=324 words=4096000 bgra=4096000 control=4095999"
        bad=shader.replace("control=4095999","control=4096000")
        result=classify("\n".join((native,shader,bad,shader+PRIVATE,shader.replace("calls=10","calls=0"),
                                   "RX PASS translated Metal shader digests","RX END Darwin Venus OK")))
        self.assertEqual(result["counts"],{"venus.fki_submit":1,"venus.fki_msl":1,
                                            "gpu.translated":1,"venus.fki_done":1})
        self.assertNotIn(PRIVATE,str(result))
        boot=classify("RX HALT disposable handoff without Darwin banner")
        self.assertEqual(boot["first_issue"]["event"],"efi.handoff_timeout")

    def test_normal_boot_and_registration_do_not_prove_gui(self):
        e = classify("\n".join((
            "RX original installed selection 0000000000000001",
            "ACMTRM: _startPolicy: startingInBaseSystem=NO startingInNormalOS=YES extra=" + PRIVATE,
            "Waiting for DSMOS...",
            "DSMOS has arrived",
            "ACMTRM: _startPolicy: startingInBaseSystem=YES startingInNormalOS=NO")))
        self.assertEqual(e["counts"], {"efi.system_selection":1,"xnu.normal_os":1,
                                      "xnu.dsmos_wait":1,"xnu.dsmos_registered":1})
        self.assertIsNone(e["first_issue"])
        self.assertNotIn(PRIVATE,str(e))
        after = classify('Mac OSInstaller[93]: ISAP: Done with Phase "Template Migration"')
        self.assertEqual(after["counts"], {"installer.migrated":1})

    def test_device_profile_stays_distinct_from_active_hardware(self):
        event = classify("\n".join(f"RX PASS GPD modules=19 firmware=738 phase={mode}"
                                   for mode in ("boot","s2idle","S3",PRIVATE)))
        self.assertEqual(event["counts"], {"linux.gpd_boot":1,"linux.gpd_s2idle":1,"linux.gpd_s3":1})
        self.assertEqual(event["measurements"], {"gpd_firmware_files":738})
        self.assertNotIn(PRIVATE,str(event))

    def test_darwin_memory_accounting(self):
        good = "RX PASS Darwin RAM pages=16384 free=15869 large=512 checks=26 wake=2"
        found = classify("\n".join([good, good+" "+PRIVATE, good.replace("15869", "16384"),
            "ryxunx: Darwin RAM validation failed (-71) "+PRIVATE]))
        self.assertEqual(found["counts"], {"linux.darwin_ram":1, "linux.darwin_ram_error":1})
        self.assertNotIn(PRIVATE, str(found))

    def test_xnu_services_and_open_provider_are_distinct(self):
        result=classify("RX PASS Darwin I/O disk=size+read+sync wake=2\n"
                        "RX PASS Darwin I/O tablet+keyboard xnu0-ARP wake=1\n"
                        "ryxunx: device transaction failed step=4 " + PRIVATE)
        self.assertEqual(result["counts"],{"linux.darwin_disk":1,"linux.darwin_devices":1,
                                            "linux.darwin_devices_error":1})
        self.assertNotIn(PRIVATE,str(result))
        provider=classify("RX EFI RNG raw seed available\n"
                          "RX PROVIDER ryxunx-diskless-only selftest=passed\n"
                          "RX STATE ticks=1 crypto_registered=1 open_provider_ready=1")
        self.assertEqual(provider["counts"],{"xnu.boot_seed":1,"xnu.open_provider":1})
        self.assertEqual(provider["measurements"],{"crypto_registered":1,"open_provider_ready":1})

    def test_gpt_errors_and_counts(self):
        result = classify("RX PASS FKI disk GPT=primary+backup probes=26 calls=338 wake=2\n"
                          "ryxunx: disk transaction failed step=2 " + PRIVATE)
        self.assertEqual(result["counts"], {"linux.fki_gpt":1, "linux.fki_disk_error":1})
        self.assertEqual(result["first_issue"]["line"], 2)
        self.assertNotIn(PRIVATE, str(result))

    def test_power_and_console_events(self):
        data = "\n".join((
            "RX PASS FKI battery=76% ac=1 charging=1 uv=11850000",
            "RX PASS XNU mirror glyphs wake=1 ac=1",
            "RX PASS FKI battery=75% ac=0 charging=0 uv=11400000",
            "RX PASS XNU console glyphs wake=2 cpus=24",
            "RX PASS FKI battery=76% ac=1 charging=0 uv=11400000",
            "RX PASS XNU console glyphs wake=2 cpus=24 " + PRIVATE,
        ))
        result = classify(data)
        self.assertEqual(result["counts"], {"linux.battery_ac": 1, "linux.battery_dc": 1,
            "linux.console_glyphs": 1, "linux.mirror_glyphs": 1})
        self.assertNotIn(PRIVATE, str(result))

    def test_linked_pe_is_distinct_from_userspace(self):
        event = classify("\n".join([
            "RX PASS linked Darwin=25 PE_init_platform+bootargs+console+SecureDT cpus=24 portrait=1",
            "RX PASS XSAVE64/XRSTOR64 opmask=832 length=2432 k7+zmm4+zmm31",
            "RX TOPOLOGY llc_threads=24 llc_slots=32 smt=2 threads=24 slots=32",
            "PKDownloadError error 8 " + PRIVATE,
            "ryxunx: development PE guest rip=ffffff8000101050 va=" + PRIVATE]))
        self.assertEqual(event["first_issue"], {"line":4,"event":"xnu.install_download_error"})
        self.assertEqual(event["measurements"], {"darwin_pe_cpus":24,"xsave_bytes":2432,
                                                 "package_threads":24,"apic_slots":32})
        self.assertIn("linux.linked_pe",event["counts"])
        self.assertIn("linux.linked_error",event["counts"])
        self.assertNotIn("xnu.launchd",event["counts"])
        self.assertNotIn("ffffff8",str(event))
        check_clear(self,str(event))

    def test_panic_site_requires_provider_evidence(self):
        line = "RX HALT vm_map_store_crypto_init page_fault provider="
        self.assertIn("xnu.crypto_init_error",classify(line+"absent")["counts"])
        for other in ("unknown","present"):
            self.assertEqual(classify(line+other)["counts"],{"xnu.vm_map_error":1})
        self.assertNotIn("xnu.crypto_init_error",classify(
            "RX STATE ticks=0 crypto_registered=0\npanic(cpu 0)")["counts"])

    def test_development_kernel_events(self):
        self.add("boot/public-host-24-fileset.a.log",
                 "RX STATE ticks=0 tasks=1 cpus=1 crypto_registered=0 threads=19 opmask=832\n"
                 "RX TOPOLOGY llc_threads=24 llc_slots=32 threads=24 slots=32\n"
                 "panic(cpu 0 caller 0xffffff8888888888): " + PRIVATE)
        self.add("boot/public-intel-kvm-4-fileset.b.log",
                 "RX STATE ticks=0 tasks=1 cpus=1 crypto_registered=0 threads=12 opmask=1088")
        self.add("guest.log","RX USB s2idle port-ids=retained\nRX PASS guest-s2idle-resume elapsed=7")
        records = {r["source"]: r for r in c.test_logs(self.base)}
        self.assertEqual(records["development-amd"]["measurements"]["kernel_threads"],19)
        self.assertEqual(records["development-intel"]["measurements"]["opmask_offset"],1088)
        self.assertEqual(records["development-amd"]["measurements"]["crypto_registered"],0)
        self.assertIn("linux.usb_ids_same",records["linux-vm"]["counts"])
        self.assertIn("linux.s2idle",records["linux-vm"]["counts"])
        self.assertNotIn("ffffff88",str(records))
        check_clear(self,str(records))

    def test_oversize_file(self):
        p=self.add("noisy.log","Darwin Kernel Version 25.6.0\n"+PRIVATE*40+
                   "\nRX PASS XNU SecureDT cpus=24 tested=24 amd-family=26\npanic: "+PRIVATE)
        with patch.object(c,"MAX_LOG",1024):
            ev=c.from_file(p,"manual")
        self.assertTrue(ev["truncated"])
        self.assertIn("xnu.darwin",ev["counts"])
        self.assertIn("kernel.panic",ev["counts"])
        self.assertEqual(ev["measurements"]["visited_cpus"],24)
        check_clear(self,str(ev))

    def test_regular_files_only(self):
        p=self.add("outside.log","panic: "+PRIVATE)
        if os.name!="nt":
            (self.base/"alias").symlink_to(p)
            self.assertEqual(c.from_file(self.base/"alias","manual")["status"],"not-regular")
            os.mkfifo(self.base/"stream")
            self.assertEqual(c.from_file(self.base/"stream","manual")["status"],"not-regular")
        self.assertEqual(c.from_file(self.base,"manual")["status"],"not-regular")

    def test_mixed_vm_logs(self):
        self.add("boot/a-ovmf-recovery-case.log","hello, launchd\nBaseSystem environment starting.")
        self.add("guest.log","RX PASS XNU SecureDT cpus=24 tested=24 amd-family=26\nRX END OK")
        self.add("desktop.txt","RX_MAC desktop display=1 appkit_window=1 finder=1 dock=1")
        self.add("metal.txt","RX_MAC metal device="+PRIVATE+" elements=4194304 wrong=0")
        self.add("secret-other.log","panic: "+PRIVATE)
        self.add("boot/verify.123/screen.log","RX RECOVERY PASS standalone-screen=2560x1600")
        records = {r["source"]:r for r in c.test_logs(self.base)}
        self.assertEqual(len(records),5)
        self.assertEqual(records["linux-vm"]["measurements"]["visited_cpus"],24)
        self.assertIn("test.recovery_screen",records["recovery-scanout"]["counts"])
        self.assertIn("mac.finder_dock",records["mac-desktop-probe"]["counts"])
        self.assertNotIn("mac.finder_dock",records["standalone-recovery"]["counts"])
        self.assertIn("mac.metal_correct",records["mac-metal-probe"]["counts"])
        self.assertNotIn("mac.metal_correct",records["linux-vm"]["counts"])
        check_clear(self,str(records))

    def test_archive_actual(self):
        p=self.add("SecretSSID.log",f"RX PASS fki cpu=128-roundtrips {PRIVATE}\namdgpu timeout {PRIVATE}")
        doc=c.report(local_only=True,extra=[p])
        path=c.archive(doc,self.base/"private")
        with zipfile.ZipFile(path) as z:
            self.assertIsNone(z.testzip())
            self.assertEqual(set(z.namelist()),{"report.json","summary.txt"})
            for member in z.infolist():
                self.assertEqual((member.external_attr>>16)&0o777,0o600)
                check_clear(self,z.read(member).decode())
            saved=json.loads(z.read("report.json"))
            self.assertEqual(saved["schema"],1)
            if sys.platform=="darwin":
                self.assertEqual(saved["system"]["system"],"macOS")
                self.assertIn("launchd",saved["system"]["running"])
                self.assertIn("screen_query",saved["system"])
                if os.environ.get("GITHUB_ACTIONS")=="true":
                    self.assertIn("WindowServer",saved["system"]["running"])
                    print("::notice title=Diagnostics::local archive verified for launchd and WindowServer")
            self.assertIn("linux.gpu_error",saved["evidence"][-1]["counts"])
            check_clear(self,json.dumps(saved,ensure_ascii=False))
        if os.name!="nt":
            self.assertEqual(stat.S_IMODE(path.stat().st_mode),0o600)
            self.assertEqual(stat.S_IMODE(path.parent.stat().st_mode),0o700)
        print("RX PASS local diagnostics",saved["system"]["system"],"CRC permission redaction")

    def test_exclusive_and_rollback(self):
        doc=c.report(local_only=True)
        with self.assertRaises(ValueError):
            c.archive(doc,c.ROOT)
        with patch.object(c,"datetime") as clock, patch.object(c.secrets,"token_hex",return_value="constant"):
            clock.now.return_value=datetime(2026,1,1)
            p=c.archive(doc,self.base)
            data=p.read_bytes()
            with self.assertRaises(FileExistsError):
                c.archive(doc,self.base)
            self.assertEqual(p.read_bytes(),data)
        with patch.object(zipfile.ZipFile,"writestr",side_effect=OSError("full")):
            with self.assertRaises(OSError):
                c.archive(doc,self.base/"full")
        self.assertEqual(list((self.base/"full").iterdir()),[])

    def test_preview_writes_nothing(self):
        dest=self.base/"none"
        args=["collect.py","--local-only","--preview","--output",str(dest)]
        buf=io.StringIO()
        with patch.object(sys,"argv",args),contextlib.redirect_stdout(buf):
            c.main()
        self.assertEqual(json.loads(buf.getvalue())["schema"],1)
        self.assertFalse(dest.exists())


if __name__=="__main__":
    unittest.main()
