# SPDX-License-Identifier: GPL-2.0-only
"""Translate untrusted console text into a closed set of events, never excerpts."""
from collections import Counter, deque
import re

RULES = {
    "linux.ready": r"^RX PASS uefi nvme xhci tablet keyboard drm",
    "linux.input": r"^RX PASS usb-input=tablet\+keyboard",
    "linux.touch": r"^RX PASS touch=direct-press-release",
    "linux.scanout": r"^RX PASS scanout=2560x1600 pixels=6",
    "linux.mirror": r"^RX PASS mirror=1920x1080 fit=1728x1080 border=96$",
    "linux.console_glyphs": r"^RX PASS XNU console glyphs wake=\d+ cpus=\d+$",
    "linux.mirror_glyphs": r"^RX PASS XNU mirror glyphs wake=\d+ ac=[01]$",
    "linux.fki": r"^RX PASS fki cpu=128-roundtrips",
    "linux.fki_arp": r"^RX PASS xnu0 ARP request and reply",
    "linux.fki_wlan": r"^RX PASS FKI to WPA2 station via xnu0 packets=6 loss=0$",
    "linux.fki_lan": r"^RX PASS FKI to virtual e1000e cable via xnu0 packets=6 loss=0$",
    "linux.fki_power_disk": r"^RX PASS FKI platform clock battery=75% NVMe-GPT",
    "linux.fki_gpt": r"^RX PASS FKI disk GPT=primary\+backup probes=\d{1,3} calls=\d{1,5} wake=[012]$",
    "linux.fki_disk_error": r"ryxunx: disk transaction failed",
    "linux.darwin_disk": r"^RX PASS Darwin I/O disk=size\+read\+sync wake=[012]$",
    "linux.darwin_devices": r"^RX PASS Darwin I/O tablet\+keyboard xnu0-ARP wake=[012]$",
    "linux.darwin_wifi": r"^RX PASS Darwin network WPA2 tx=(?:[6-9]|[1-9]\d{1,6}) rx=(?:[6-9]|[1-9]\d{1,6}) loss=0$",
    "linux.darwin_lan": r"^RX PASS Darwin network e1000e tx=(?:[6-9]|[1-9]\d{1,6}) rx=(?:[6-9]|[1-9]\d{1,6}) loss=0$",
    "linux.darwin_frame_error": r"ryxunx: Darwin frame transaction failed \(-?\d+\)",
    "linux.madt": r"^RX PASS Q35 MADT enabled=[1-9]\d? ioapics=1$",
    "linux.gpd_boot": r"^RX PASS GPD modules=19 firmware=[1-9]\d{0,4} phase=boot$",
    "linux.gpd_s2idle": r"^RX PASS GPD modules=19 firmware=[1-9]\d{0,4} phase=s2idle$",
    "linux.gpd_s3": r"^RX PASS GPD modules=19 firmware=[1-9]\d{0,4} phase=S3$",
    "linux.darwin_devices_error": r"ryxunx: device transaction failed",
    "linux.kc_staged": r"^RX PASS Intel Mach-O staged",
    "linux.image_nx": r"^RX PASS data-only image NX$",
    "linux.linked_pe": r"^RX PASS linked Darwin=25 PE_init_platform\+bootargs\+console\+SecureDT cpus=\d{1,3} portrait=[01]$",
    "linux.linked_guard": r"^RX PASS linked PE refuses missing XNU$",
    "linux.xnu_machine": r"^RX PASS Darwin machine cpus=\d{1,3} slots=\d{1,5} mask=\d{1,4} ns=\d{9,10} ticks=\d{1,12} checks=\d{1,3} wake=[012]$",
    "linux.xnu_machine_error": r"ryxunx: CPU validation failed",
    "linux.darwin_ram": r"^RX PASS Darwin RAM pages=16384 free=15869 large=512 checks=[1-9]\d{0,2} wake=[012]$",
    "linux.darwin_ram_error": r"ryxunx: Darwin RAM validation failed \(-?\d{1,6}\)",
    "linux.darwin_threads": (r"^RX PASS Darwin threads phase=(?:boot|resume[12]|network|venus) "
                             r"jobs=([1-9][0-9]{0,7}) waits=([1-9][0-9]{0,7}) switches=([1-9][0-9]{0,8})$"),
    "linux.darwin_gs": r"^RX PASS Darwin GS cpus=([1-9]\d{0,2}) checks=\d{1,3} traps=\1 visits=\d{1,8} wake=[012]$",
    "linux.nmi_roundtrip": r"^RX PASS FKI NMI private-GS Linux-GS private-GS$",
    "linux.nmi_error": r"ryxunx: NMI probe failed ",
    "linux.linked_error": r"ryxunx: (?:platform entry failed|development PE guest rip=)",
    "linux.xsave": r"^RX PASS XSAVE64/XRSTOR64 opmask=(?:832|1088) length=(?:2432|2688) k7\+zmm4\+zmm31$",
    "linux.fki_cpu": r"^RX PASS FKI separate-space pages=",
    "linux.pe": r"^RX PASS XNU SecureDT cpus=",
    "linux.pe_integrity_test": r"^RX PASS rejected-corrupt-platform",
    "linux.diagnostics": r"^RX PASS diagnostics zip=2 mode=0600",
    "linux.link": r"^RX PASS lan=dhcp-e1000e",
    "linux.lan_arp": r"^RX PASS lan=virtual-gateway-arp$",
    "linux.wifi_data": r"^RX PASS wifi=virtual-wpa2-ccmp namespaces=2 packets=6 loss=0$",
    "linux.ble_gatt": r"^RX PASS ble=vhci-gatt battery-service=75% reads=3$",
    "linux.darwin_ble": r"^RX PASS Darwin XnuChan BLE GATT reads=6 events=14 fragments=2 disconnects=2$",
    "linux.darwin_ble_recovery": r"^RX PASS Darwin XnuChan malformed packet, exclusive open and early disconnect$",
    "linux.darwin_ble_error": r"ryxunx: ATT exchange failed op=[123] rc=-\d{1,5}\b",
    "linux.wifi_sim": r"^RX PASS wifi=hwsim-associated",
    "linux.ble_sim": r"^RX PASS ble=virtual-le-advertisement-received",
    "linux.battery_sim": r"^RX PASS acpi-pack=75%-discharging",
    "linux.battery_ac": r"^RX PASS FKI battery=76% ac=1 charging=1 uv=11850000$",
    "linux.battery_dc": r"^RX PASS FKI battery=75% ac=0 charging=0 uv=11400000$",
    "linux.live_charger": r"^RX PASS live charger=[01]$",
    "linux.darwin_battery": (r"^RX PASS Darwin battery (?:ac=0 level=75 capacity=3130 full=4174 current=-632"
                             r"|ac=1 level=76 capacity=3172 full=4174 current=1046) source=energy$"),
    "linux.power_refresh_error": r"ryxunx: battery refresh failed \(-?\d{1,6}\)",
    "linux.suspend": r"^RX PASS QMP observed suspended|PM: suspend entry",
    "linux.resume": r"^RX PASS guest-s3-resume|PM: suspend exit",
    "linux.s2idle": r"^RX PASS guest-s2idle-resume elapsed=\d+$",
    "linux.usb_ids_same": r"^RX USB (?:s2idle|S3) port-ids=retained$",
    "linux.usb_ids_changed": r"^RX USB (?:s2idle|S3) port-ids=reenumerated$",
    "linux.resume_input": r"^RX PASS post-resume display\+input",
    "linux.resume_pe": r"^RX PASS retained PE session, SecureDT, power and NVMe-GPT after S3",
    "linux.end": r"^RX END OK$",
    "linux.shutdown": r"reboot: Power down",
    "linux.external_module": r"loading out-of-tree module|module license .*taints kernel",
    "linux.unsigned_module": r"module verification failed:",
    "linux.xhci_reinit": r"xHC error in resume|root hub lost power or was reset",
    "linux.wifi_error": r"iwlwifi.*(?:fail|timed out|error|microcode sw error)",
    "linux.network_error": r"(?:r8169|r8125|e1000e).*(?:error|timeout|timed out)",
    "linux.bluetooth_error": r"(?:btusb|Bluetooth: hci).*(?:fail|error|timed out)",
    "linux.usb_error": r"usb .*(?:device descriptor read.*error|unable to enumerate|over-current)",
    "linux.gpu_error": r"amdgpu.*(?:failed|timeout|fault|error|reset)",
    "linux.display_error": r"(?:drm|xnu-vt|HDMI|EDID).*(?:failed|invalid|timeout|\*error\*)",
    "linux.touch_error": r"(?:i2c_hid|hid-multitouch|NVTK0603).*(?:failed|error|timed out)",
    "xnu.nvme_error": r"AppleNVMe.*(?:assert failed|timeout|reset|error)",
    "linux.storage_error": r"(?:\bnvme|I/O error).*(?:reset|timeout|error|abort|fail)",
    "linux.power_error": r"ACPI (?:BIOS )?Error|PM:.*(?:failed|error)|unable to freeze tasks",
    "linux.firmware_error": r"Direct firmware load .* failed|firmware: failed to load",
    "linux.fki_error": r"(?:ryxunx|fki|rx_machine|rx_stage).*(?:exception|failed|unknown symbol)",
    "linux.kernel_error": r"BUG:|Oops:|soft lockup|hard LOCKUP|general protection fault|WARNING: CPU:",
    "kernel.panic": r"\bpanic\(|\bpanic:|\bkernel panic",
    "cpu.unsupported": r"\bUnsupported CPU\b",
    "xnu.efi": r"^OVMF virtual runtime ",
    "efi.apfs_loaded": r"^RX original verified APFS Preboot, starting boot\.efi 0{16}$",
    "efi.console": r"^RX original console 0{16}$",
    "efi.datahub": r"^RX original Q35 Data Hub 0{16}$",
    "efi.console_error": r"^#\[EB\.B\.MN\|!\] Err\(0xE\) <- EB\.G\.ICM$",
    "efi.loader_error": r"^RX original stopped [0-9a-f]{16}$",
    "efi.handoff": r"^#\[EB\|LOG:HANDOFF TO XNU\]",
    "efi.system_selection": r"^RX original installed selection 0{15}1$",
    "installer.restore": r"^.*<Notice>: boot-args = .* -restore .*auth-root-dmg=file:///com\.apple\.installer/x86_64SURamDisk\.dmg",
    "installer.postinstall": r"<Notice>: boot-args = -v serial=3 -bsdmgroot$",
    "installer.migrated": r'OSInstaller\[\d+\]: ISAP: Done with Phase "Template Migration"',
    "xnu.normal_os": r"^ACMTRM: .*startingInBaseSystem=NO startingInNormalOS=YES\b",
    "xnu.dsmos_wait": r"^Waiting for DSMOS\.\.\.$",
    "xnu.dsmos_smc_error": r"\bDSMOS:\s*SMC returned incorrect key\b",
    "xnu.dsmos_registered": r"^DSMOS has arrived$",
    "xnu.image4_error": r"image4 interface not available @kern_trustcache\.c:\d+",
    "xnu.amfi_error": r"amfi interface (?:not available|is stale: \d+) @kern_trustcache\.c:\d+",
    "xnu.boot_seed": r"^RX EFI RNG raw seed available$",
    "xnu.open_provider": r"^RX PROVIDER ryxunx-diskless-only selftest=passed$",
    "xnu.platform_driver_error": r'Unable to find driver for this platform: "ACPI"\. @IOPlatformExpert\.cpp:\d+',
    "xnu.q35_error": r"RX Q35 rejected firmware code=-\d+|ryxunx: Q35 CPU (?:preparation|enrollment) (?:failed|pass=)",
    "xnu.q35_madt": r"^RX Q35 MADT cpus=[1-9]\d? ioapics=1$",
    "xnu.q35_registered": r"^RX Q35 CPU pass=0 count=[1-9]\d?$",
    "xnu.q35_started": r"^RX Q35 CPU pass=1 count=[1-9]\d?$",
    "xnu.q35_online": r"^RX Q35 CPU running=([1-9]\d?) expected=\1$",
    "xnu.loader_error": r"ryxunx EFI error|Cannot claim unslid kernel region",
    "xnu.entry": r"^Handing CPU to XNU",
    "xnu.topology_error": r"^RX TOPOLOGY .* threads=[1-9]\d* slots=0\b",
    "xnu.topology": r"^RX TOPOLOGY .* threads=[1-9]\d* slots=[1-9]\d*\b",
    "xnu.crypto_error": r"g_crypto_funcs\s*(?:==\s*NULL|!=\s*NULL)|corecrypto.*failed to register",
    "xnu.crypto_init_error": r"^RX HALT vm_map_store_crypto_init page_fault provider=absent$",
    "xnu.vm_map_error": r"^RX HALT vm_map_store_crypto_init page_fault provider=(?:unknown|present)$",
    "xnu.install_download_error": r"\bPKDownloadError\b",
    "installer.root_verified": r"^imageboot_setup_new: successfully authenticated /macOS Install Data/BaseSystem\.dmg$",
    "installer.storage_verified": r"OSInstaller\[\d+\]: Storage system check exit code is 0\.",
    "installer.signal_error": r"Language Chooser\[\d+\]: Child process exited (?:[1-9]|[1-9]\d)\b",
    "installer.constraint_error": (r"MobileSoftwareUpdate\.UpdateBrainService \[\d+\]\) <Notice>: "
                                  r"xpcproxy exited due to OS_REASON_CODESIGNING \| Launch Constraint Violation"),
    "installer.update_error": r"OSInstaller\[\d+\]: Operation: Install Mobile Software Update failed",
    "media.hfs_verified": r"^RX PASS HFS\+ installer bytes=\d+ verified_chunks=\d+$",
    "xnu.darwin": r"Darwin Kernel Version \d+\.\d+",
    "xnu.acpi": r"ACPI: [1-9]\d* ACPI AML tables successfully",
    "xnu.apfs": r"apfs_module_start:.*load:",
    "xnu.efi_error": r"AppleEFIRuntime\([0-9.]+\)",
    "xnu.acpi_timeout": r"busy timeout.*AppleACPICPU",
    "xnu.wait_root": r"Still waiting for root device|Waiting for boot volume",
    "xnu.root_error": r"cannot mount root|IOFindBSDRoot.*(?:failed|error)",
    "xnu.root": r"^BSD root:|Got boot device = ",
    "xnu.recovery_mounted": r"mount-complete volume macOS Base System",
    "xnu.launchd": r"hello, launchd",
    "xnu.update": r"Restore environment starting\.",
    "xnu.recovery": r"BaseSystem environment starting\.",
    "xnu.sip_on": r"System Integrity Protection is engaged",
    "xnu.hid": r"AppleUserUSBHostHIDDevice-.*::start\(IOUSBHostInterface.*\) ok",
    "xnu.service_io_error": r"Service could not initialize: posix_spawn.*Input/output error",
    "xnu.windowserver": r"Successfully spawned WindowServer\[",
    "xnu.recovery_agent": r"Successfully spawned RecoveryOS Agent\[",
    "xnu.language_ui": r"Language Chooser\[\d+\]: show choice window",
    "xnu.windowserver_exit": r"\(system/com\.apple\.WindowServer \[\d+\]\).*exited due to",
    "mac.appkit": r"RX_MAC desktop display=1 appkit_window=1",
    "mac.finder_dock": r"RX_MAC desktop .*finder=1 dock=1",
    "mac.native_ui": r"^RX_TAHOE desktop displays=[1-9]\d? finder=1 dock=1 windows=3 resizes=9 controls=9$",
    "mac.native_ui_error": r"^RX_TAHOE (?:desktop failed phase=[0-5]|windowserver=0|desktop displays=\d{1,2} (?:finder=0 dock=[01]|finder=1 dock=0) windows=3 resizes=9 controls=9)$",
    "mac.native_blit": r"^RX_TAHOE metal blits=3 bytes=147456 failed_passes=0$",
    "mac.native_blit_error": r"^RX_TAHOE metal (?:unavailable|failed phase=[0-5]|blits=3 bytes=147456 failed_passes=[123])$",
    "mac.metal_correct": r"RX_MAC metal .* elements=4194304 wrong=0\b",
    "mac.metal_error": r"RX_MAC metal unavailable|RX_MAC metal .* wrong=[1-9]",
    "mac.raster": r"^RX_MAC raster BGRA8 2560x1600 x3 verified$",
    "mac.raster_error": r"^RX_MAC raster pass=[123] pixels=4096000 wrong=[1-9]",
    "venus.clients": r"^255 clients: ok$",
    "venus.blobs": r"^more blobs than 1024 descriptors: ok$",
    "venus.raster": r"^RX PASS Venus Radeon 890M raster x3$",
    "venus.fki_absent": r"^RX PASS Darwin DRM reports absent service$",
    "venus.fki_context": r"^RX PASS Darwin DRM Venus calls=11 parameters=7 capset=4 bytes=160 context=matched$",
    "venus.fki_submit": (r"^RX PASS Darwin Venus submission calls=[1-9]\d{0,6} bytes=[1-9]\d{0,10} "
                         r"raster=4194304 control=4194303$"),
    "venus.fki_msl": (r"^RX PASS Darwin Venus MSL calls=[1-9]\d{0,6} bytes=[1-9]\d{0,10} "
                      r"words=4096000 bgra=4096000 control=4095999$"),
    "venus.fki_done": r"^RX END Darwin Venus OK$",
    "gpu.private_metallib": r"^RX PASS private metallib matched host digest$",
    "gpu.translated": r"^RX PASS translated Metal shader digests$",
    "efi.sample": r"^RX PASS disposable sample preserved disk and firmware metadata$",
    "efi.handoff_timeout": r"^RX HALT disposable handoff without Darwin banner$",
    "gpu.air_compute": r"^RX PASS libxnu_m2v AIR Radeon 890M 3x1048576$",
    "gpu.air_raster": r"^RX PASS libxnu_m2v BGRA8 Radeon 890M 3x4096000$",
    "gpu.air_scanout": r"^RX PASS Radeon scanout=2560x1600 BGRA8$",
    "gpu.air_mirror": r"^RX PASS Radeon mirror=1920x1080 BGRA8$",
    "gpu.air_error": r"^RX FAIL bridge ",
    "venus.mapped": r"^RX PASS Venus Radeon 890M mapped x3$",
    "venus.allocate_error": r"^FAIL vkAllocateMemory\(",
    "venus.map_error": r"^FAIL vkMapMemory\(",
    "venus.submit_error": r"^FAIL vkQueue(?:Submit|WaitIdle)\(",
    "test.failed": r"^RX FAIL |^RX RECOVERY FAIL ",
    "test.recovery_screen": r"^RX RECOVERY PASS standalone-screen=",
    "test.deadline": r"^QEMU exit 124$|qemu: terminating on signal 15.*timeout",
}
# One match per line is enough except for the two independent AppKit checks.
PATTERNS = tuple((name, re.compile(pattern, re.I)) for name, pattern in RULES.items())
FAILURES = {k for k in RULES if k.endswith(("_error", "_timeout", "_exit"))} | {
    "kernel.panic", "cpu.unsupported", "test.failed", "linux.xhci_reinit"}
NUMBERS = {
    "gpd_firmware_files": (r"^RX PASS GPD modules=19 firmware=([1-9]\d{0,4}) phase=(?:boot|s2idle|S3)$", 99999),
    "darwin_pe_cpus": (r"^RX PASS linked Darwin=25 .* cpus=(\d{1,3}) portrait=[01]$", 256),
    "darwin_cpu_slots": (r"^RX PASS Darwin machine .* slots=(\d{1,5})\b", 32768),
    "darwin_opmask": (r"^RX PASS Darwin machine .* mask=(832|1088)\b", 1088),
    "darwin_one_second_ns": (r"^RX PASS Darwin machine .* ns=(\d{9,10})\b", 1000000000),
    "xsave_bytes": (r"^RX PASS XSAVE64/XRSTOR64 opmask=\d+ length=(2432|2688)\b", 2688),
    "package_threads": (r"^RX TOPOLOGY .* threads=(\d{1,3})\b", 256),
    "kernel_threads": (r"^RX STATE .* threads=(\d{1,6})\b", 100000),
    "crypto_registered": (r"^RX STATE .* crypto_registered=([01])\b", 1),
    "open_provider_ready": (r"^RX STATE .* open_provider_ready=([01])\b", 1),
    "opmask_offset": (r"^RX STATE .* opmask=(832|1088)\b", 1088),
    "apic_slots": (r"^RX TOPOLOGY .* slots=(\d{1,5})\b", 32768),
    "secure_dt_cpus": (r"^RX PASS XNU SecureDT cpus=(\d{1,3})", 256),
    "visited_cpus": (r"^RX PASS XNU SecureDT .* tested=(\d{1,3})", 256),
    "pages": (r"^RX PASS FKI separate-space pages=(\d{1,6})", 131072),
    "switches": (r"^RX PASS FKI separate-space .* switches=(\d{1,6})", 262144),
    "kms_millihz": (r"xnu-vt: scanout \d+x\d+ (\d{4,6}) mHz", 500000),
    "xnu_cpus": (r"^RX STATE .* cpus=(\d{1,3})", 256),
    "tasks": (r"^RX STATE .* tasks=(\d{1,6})", 100000),
    "mac_width": (r"^RX_MAC panel width=(\d{2,5})", 16384),
    "mac_height": (r"^RX_MAC panel .* height=(\d{2,5})", 16384),
}
FAST = re.compile(r"RX |RX_|xnu-vt|amdgpu|iwlwifi|r8169|r8125|e1000e|bluetooth|btusb|usb|xhci|drm|HDMI|EDID|i2c_hid|NVTK|nvme|firmware|ACPI|PM:|taint|module |panic|bug:|oops|warning:|lockup|trap|fault|timeout|ryxunx|fki|rx_machine|rx_stage|darwin kernel|appleefi|boot (?:device|volume)|mount root|IOFindBSDRoot|root device|BSD root|apfs|service could|hello, launchd|environment starting|integrity protection|language chooser|successfully spawned|windowserver \[|QEMU|power down|unsupported cpu|ovmf virtual|handing cpu|i/o error", re.I)


def classify(data):
    counts = Counter()
    recent = deque(maxlen=16)
    serial_panics = deque(maxlen=16)
    observations = {}
    first_issue = None
    for line_number, original in enumerate(data.split("\n"), 1):
        line = original[:2048].strip()
        # The boot monitor can read the same panic from XNU's diagnostic
        # buffer after it has already appeared on the serial port. Only
        # suppress the monitor copy. Two real serial events remain two.
        if line.startswith("panic(cpu "):
            serial_panics.append("".join(c if c.isprintable() else " " for c in line[:300]).strip())
        elif line.startswith("XNU | ") and line[6:].strip() in serial_panics:
            continue
        if (not FAST.search(line) and not line.startswith(("255 clients:", "more blobs than","FAIL vk","#[EB"))
                and not re.search(r"PKDownloadError|g_crypto_funcs|corecrypto|imageboot_setup_new|OSInstaller\["
                                  r"|UpdateBrainService|(?:image4|amfi) interface|DSMOS|startingInNormalOS"
                                  r"|boot-args =",line,re.I)):
            continue
        if line.startswith(("RX ", "RX_MAC", "xnu-vt")):
            for key, (pat, maximum) in NUMBERS.items():
                m = re.search(pat, line)
                if m and int(m[1]) <= maximum:
                    observations[key] = int(m[1])
        for key, pattern in PATTERNS:
            match = pattern.search(line)
            if match:
                if key == "linux.darwin_threads":
                    jobs, waits, switches = map(int, match.groups())
                    if switches != 2 * (jobs + waits):
                        break
                    # A module reload starts a fresh series. Keep the high
                    # water mark without retaining IDs or register values.
                    if switches > observations.get("darwin_thread_switches", 0):
                        observations.update(darwin_thread_switches=switches,
                                            darwin_thread_jobs=jobs, darwin_thread_waits=waits)
                counts[key] += 1
                event = {"line": line_number, "event": key}
                if key in FAILURES and not first_issue:
                    first_issue = event
                if not recent or recent[-1]["event"] != key:
                    recent.append(event)
                if key not in ("mac.appkit", "kernel.panic"):
                    break
    return {"counts": dict(counts), "last_events": list(recent),
            "first_issue": first_issue, "measurements": observations}
