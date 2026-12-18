# SPDX-License-Identifier: GPL-2.0-only
"""Translate untrusted console text into a closed set of events, never excerpts."""
from collections import Counter, deque
import re

RULES = {
    "hosted.cpu": r"^RX PASS hosted CPU=(?:1|23) worlds=\d+ user=\d+ syscalls=\d+ errors=0$",
    "hosted.linux": r"^RX BOOT (?:hosted-kernel|hosted-kc|hosted-recovery|tahoe-hosted|tahoe-bridge) AMD cpus=24$",
    "hosted.overlay": r"^RX VERIFIED isolated writable overlay$",
    "hosted.media": r"^RX VERIFIED hosted trial metadata unchanged$",
    "hosted.recovery_media": r"^RX VERIFIED recovery disk metadata unchanged$",
    "hosted.recovery_tmpfs_error": r"Kext com\.apple\.filesystems\.tmpfs not found for load",
    "hosted.handoff": r"xnu86: entering XNU cpu0 at ",
    "hosted.driver": r"^XnuPlatform: hosted by Linux",
    "hosted.framebuffer": r"^XnuPlatform: XnuAppleIntelFramebuffer is up$",
    "hosted.panel": r"^RX VERIFIED hosted KMS (?:2560x1600|1600x2560) 14(?:3[5-9]|4[0-4])\d{2} mHz$",
    "hosted.gpu_transport": r"^RX VERIFIED hosted Venus transport ready$",
    "hosted.gpu_context": r"^XnuDrm: Venus capabilities verified calls=11 context=4$",
    "hosted.gpu_error": r"^XnuDrm: Venus negotiation failed ",
    "hosted.gpu_manager": r"^XnuPlatform: AppleGPUWrangler is up$",
    "hosted.mirror": r"^RX VERIFIED hosted mirror 1920x1080 samples=32400 orientation=(?:right-up|landscape)$",
    "hosted.apfs": r"^authenticate_root_hash:\d+: disk\d+s\d+ successfully validated on-disk root hash",
    "hosted.sandbox": r"^Security policy loaded: Seatbelt sandbox policy \(Sandbox\)",
    "hosted.sandbox_error": r"sandbox(?: initialization|_init) failed",
    "hosted.rename_error": r"^RX LOCK unix=488 count=[1-9]\d{0,4} rc=0$",
    "hosted.fault_error": r"xnu86: XNU cpu\d+ faulted:",
    "hosted.startup": r"Early boot complete\. Continuing system boot\.",
    "hosted.power": r"^RX VERIFIED hosted IOPMPowerSource discharge-charge-discharge$",
    "hosted.hci": r"^RX HCI bound to virtual HCI_CHANNEL_USER$",
    "hosted.hci_tx": r"^RX HCI controller received first frame$",
    "hosted.hci_rx": r"^RX HCI sent first controller frame to FKI$",
    "hosted.ble_peer": r"^RX LINK virtual BLE advertiser ready$",
    "hosted.hid": r"^XnuHID: keyboard up, pointer up, input ring at ",
    "hosted.touch": r"^XnuHID: digitizer .*IOHIDInterface > IOHIDEventDriver",
    "hosted.touch_frame": r"^XnuHID: digitizer contacts=(?:[0-9]|10) result=0$",
    "hosted.touch_error": r"^XnuHID: digitizer contacts=\d+ result=-?[1-9]",
    "hosted.wifi": r"^XnuWiFi: Linux's radio: [1-9]\d{0,2} channels, ",
    "hosted.wifi_scan": r"^XnuWiFi: scan over: [1-9]\d{0,2} networks, 0x0$",
    "hosted.wifi_join": r"^XnuWiFi: macOS joins a network$",
    "hosted.wifi_authorized": r"^RX VERIFIED hosted WPA2 peer authorized$",
    "hosted.wifi_echo": r"^RX VERIFIED hosted WPA2 ARP and ICMP replies=3$",
    "hosted.hci_report": r"^RX HCI relayed LE advertising report to FKI$",
    "hosted.ble_att": r"^RX LINK ATT peer connected$",
    "hosted.ble_read": r"^RX LINK ATT battery read replied$",
    "hosted.ble_notify": r"^RX LINK ATT battery notification sent$",
    "hosted.ble_disconnect": r"^RX LINK ATT peer disconnected$",
    "hosted.absolute_touch": r"^RX VERIFIED absolute touch hosted recovery$",
    "hosted.touch_selection": r"^RX VERIFIED touch selection hosted recovery$",
    "hosted.pm_park": r"RX PM parked cpus=(?:1|2|4|8|12|16) io=idle storage=flushed round=[1-9]\d*$",
    "hosted.pm_abort": r"RX PM rejected parked=\d+ cpus=\d+ error=-\d+$",
    "hosted.pm_release": r"RX PM released cpus=(?:1|2|4|8|12|16) round=[1-9]\d*$",
    "hosted.pm_s2idle": r"^RX VERIFIED hosted resume s2idle windowserver=1 power=1$",
    "hosted.pm_s3": r"^RX VERIFIED hosted resume deep windowserver=1 power=1$",
    "hosted.recovery_panel": r"^RX VERIFIED language panel hosted recovery$",
    "hosted.recovery_keys": r"^RX VERIFIED arrow keys hosted recovery$",
    "hosted.recovery_pointer": r"^RX VERIFIED pointer motion hosted recovery$",
    "hosted.usb_hotplug": r"^RX VERIFIED USB hotplug hosted recovery$",
    "hosted.ethernet": r"^XnuEthernet: en0 through the host's xnu0, ",
    "hosted.ethernet_echo": r"^RX VERIFIED hosted Ethernet ICMP replies=3$",
    "hosted.ethernet_arp": r"^RX VERIFIED hosted Ethernet ARP response$",
    "hosted.ethernet_both": r"xnu86: XNU's Ethernet: [1-9]\d* frames out, [1-9]\d* in$",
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
    "hosted_kms_millihz": (r"^RX VERIFIED hosted KMS (?:2560x1600|1600x2560) (\d{6}) mHz$", 500000),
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
        # Strip only a Linux printk timestamp followed by our XNU transport.
        # Never retain the rest of the line in the diagnostic artifact.
        line = re.sub(r"^\[\s*\d{1,9}\.\d{1,9}\]\s+xnu:\s*", "", line)
        # The boot monitor can read the same panic from XNU's diagnostic
        # buffer after it has already appeared on the serial port. Only
        # suppress the monitor copy. Two real serial events remain two.
        if line.startswith("panic(cpu "):
            serial_panics.append("".join(c if c.isprintable() else " " for c in line[:300]).strip())
        elif line.startswith("XNU | ") and line[6:].strip() in serial_panics:
            continue
        if (not FAST.search(line) and not line.startswith(("255 clients:", "more blobs than","FAIL vk","#[EB",
                                                       "Xnu", "xnulinux:", "Security policy loaded:", "sandbox",
                                                       "authenticate_root_hash:"))
                and "xnu86:" not in line and "Early boot complete." not in line
                and not re.search(r"PKDownloadError|g_crypto_funcs|corecrypto|imageboot_setup_new|OSInstaller\["
                                  r"|UpdateBrainService|(?:image4|amfi) interface|DSMOS|startingInNormalOS|Kext com\.apple\."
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


# Linux's console is the transport for XNU in this lab. Require the
# timestamp and transport prefix to avoid grafting a stock EFI transcript
# or a desktop probe onto a partial bridge boot. This is a test oracle,
# not attestation. No user data, device IDs or paths leave this function.
_TS = r"^\[\s*\d{1,9}\.\d{1,9}\]\s+"
_XNU = _TS+r"xnu: "
WINDOWSERVER_FAULT = (r"\(system/com\.apple\.WindowServer \[\d+\]\).{0,128}exited due to "
                      r"SIG(?:ABRT|BUS|SEGV|ILL|FPE|TRAP)\b")
_MODE = re.compile(r"^RX BOOT (hosted-kernel|hosted-kc|hosted-recovery|tahoe-hosted|tahoe-bridge) AMD cpus=24$", re.M)


def hosted_observations(data, mode):
    if mode not in ("hosted-kernel","hosted-kc","hosted-recovery","tahoe-hosted","tahoe-bridge"):
        return {}
    data = data.replace("\r","")
    boots = list(_MODE.finditer(data))
    if len(boots)!=1 or boots[0][1]!=mode or len(re.findall(r"^RX BOOT ", data, re.M))!=1:
        return {"chain":"unverified", "failure":"session"}
    system = mode.startswith("tahoe-")
    chain = [("linux", _TS+r"fki: x86_64 host, caps ")]
    if mode != "hosted-kernel":
        chain.append(("collection", _TS+r"xnu86: kernel collection: [1-9]"))
    chain += [
        ("handoff", _TS+r"xnu86: entering XNU cpu0 at "),
        ("darwin", _XNU+r"Darwin Kernel Version 25\.5\.0: .*DEVELOPMENT_X86_64"),
        ("platform", _XNU+r"xnulinux: platform expert up"),
        ("paging", _XNU+r"xnulinux: XNU's own page tables loaded"),
        ("i386_init", _XNU+r"xnulinux: vstart done, on to i386_init"),
    ]
    if mode != "hosted-kernel":
        chain += [("sandbox",_XNU+r"Security policy loaded: Seatbelt sandbox policy"),
                  ("iokit",_XNU+r"XnuPlatform: hosted by Linux"),
                  ("bsd",_XNU+r"bsd_init:")]
    if system:
        chain += [
            ("image4",_XNU+r"root_hash_execution_cb:\d+: .*successfully validated the payload and the manifest"),
            ("root",_XNU+r"BSD root: (disk\d+s\d+),"),
            ("snapshot",_XNU+r"apfs_vfsop_mount:\d+: {disk} Rooting from snapshot with xid \d+"),
            ("trusted",_XNU+r"authenticate_root_hash:\d+: {disk} successfully validated on-disk root hash"),
            # XNU prints bsd_do_post without a final newline on some SMP boots.
            ("init",_XNU+r".{0,192}load_init_program: attempting to load /sbin/launchd$"),
            ("launchd",_XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*<Notice>: hello, launchd"),
            ("sip",_XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*System Integrity Protection is engaged\."),
            ("startup",_XNU+r".{0,192}(?:com\.apple\.xpc\.launchd\||\[System Event\]).*Early boot complete\. Continuing system boot\."),
        ]
    if mode=="hosted-recovery":
        chain += [
            ("root",_XNU+r"BSD root: (disk\d+s\d+),"),
            ("base",_XNU+r".{0,96}{disk} mount-complete volume macOS Base System,"),
            ("init",_XNU+r".{0,192}load_init_program: attempting to load /sbin/launchd$"),
            ("launchd",_XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*<Notice>: hello, launchd"),
            ("recovery",_XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*BaseSystem environment starting\."),
            ("sip",_XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*System Integrity Protection is engaged\."),
            ("windowserver",_XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*Successfully spawned WindowServer\["),
        ]
    result = {"chain":"entry", "failure":None}
    pos = boots[0].end()
    disk = ""
    for stage, pattern in chain:
        # On SMP the platform service can publish before Seatbelt prints
        # its banner. Both must be present in this boot, between i386_init
        # and the BSD checkpoint. Neither may satisfy the other.
        if stage=="sandbox":
            startup = pos
        begin = startup if stage=="iokit" else pos
        match = re.compile(pattern.replace("{disk}",disk), re.M).search(data,begin)
        if not match:
            result["failure"] = stage
            break
        if stage == "root":
            disk = re.escape(match[1])
        result["chain"] = stage
        pos = max(pos,match.end())
    if system or mode=="hosted-recovery":
        media = "hosted trial" if system else "recovery disk"
        result["overlay"] = (data[:boots[0].start()].splitlines().count("RX VERIFIED isolated writable overlay")==1
                             and data.rstrip().endswith("\nRX VERIFIED "+media+" metadata unchanged"))
        reports = re.findall(_XNU+r".{0,96}XnuHID: digitizer contacts=(\d+) result=0$",data,re.M)
        result["touch_sequence"] = (reports[:6]==["0","1","2","2","1","0"] and
            re.search(_XNU+r"XnuHID: digitizer .*IOHIDInterface > IOHIDEventDriver",data,re.M) is not None and
            "RX SENT hosted direct two-contact sequence" in data)
        samples = re.findall(_XNU+r"XnuBattery: (Battery, 75% \(3130/4174 mAh\), discharging|"
                             r"AC, 76% \(3172/4174 mAh\), charging)$",data,re.M)
        result["power_sequence"] = ([s.split(",")[0] for s in samples[:3]]==["Battery","AC","Battery"]
            and "RX VERIFIED hosted IOPMPowerSource discharge-charge-discharge" in data)
        result["normal"] = bool(re.search(_XNU+r"ACMTRM: .*startingInBaseSystem=NO startingInNormalOS=YES\b",data,re.M))
        result["windowserver_spawn"] = bool(result["chain"]=="windowserver" or (result["chain"]=="startup" and re.search(
            _XNU+r".{0,192}com\.apple\.xpc\.launchd\|.*Successfully spawned WindowServer\[",data[pos:],re.M)))
        result["windowserver_crashes"] = len(re.findall(
            _XNU+r".{0,192}com\.apple\.xpc\.launchd\|.{0,192}"+WINDOWSERVER_FAULT,data,re.M))
        if result["windowserver_crashes"] and not result["failure"]:
            result["failure"]="windowserver_crash"
        result["lan_echo"] = bool(result["overlay"] and re.search(
            _TS+r"xnu86: XNU's Ethernet: [1-9]\d* frames out, [1-9]\d* in$", data, re.M) and
            "\nRX VERIFIED hosted Ethernet ARP response\nRX VERIFIED hosted Ethernet ICMP replies=3\n" in data)
        result["wifi_scan"] = bool(re.search(
            _XNU+r"XnuWiFi: scan over: [1-9]\d{0,2} networks, 0x0$",data,re.M))
        result["wifi_echo"] = bool(result["overlay"] and result["wifi_scan"] and
            re.search(_XNU+r"XnuWiFi: macOS joins a network$",data,re.M) and
            re.search(_XNU+r"XnuWiFi: the join is over: status 0, reason 0, 0x0$",data,re.M) and
            "\nRX VERIFIED hosted WPA2 peer authorized\n" in data and
            "\nRX VERIFIED hosted WPA2 ARP and ICMP replies=3\n" in data)
        # Kernel serial and peripheral serial are appended separately.
        # Require a full off/on cycle in XNU and two distinct exchanges
        # separated by loss of association at the virtual access point.
        result["wifi_rejoin"] = bool(result["wifi_echo"] and _wifi_rejoined(data))
        result["hci_advertising"] = bool(result["overlay"] and all(event in data for event in (
            "\nRX LINK virtual BLE advertiser ready\n","\nRX HCI controller received first frame\n",
            "\nRX HCI sent first controller frame to FKI\n","\nRX HCI relayed LE advertising report to FKI\n")))
        peer = re.findall(r"^RX LINK ATT (peer connected|battery read replied|battery notification sent|"
                          r"peer disconnected)$",data,re.M)
        result["att_peer"] = bool(result["hci_advertising"] and
            peer[:4]==["peer connected","battery read replied","battery notification sent","peer disconnected"]
            and "RX FAIL virtual Battery Service" not in data)
        if not system:
            result["recovery_input"] = bool(result["overlay"] and result["windowserver_spawn"] and
                not result["windowserver_crashes"] and
                not result["normal"] and
                re.search(_XNU+r".{0,192}Language Chooser\[\d+\]: show choice window$",data[pos:],re.M) and
                "\nRX VERIFIED language panel hosted recovery\nRX VERIFIED arrow keys hosted recovery\n"
                "RX VERIFIED pointer motion hosted recovery\n" in data[pos:])
            for kind in ("s2idle","deep"):
                result["resume_"+kind] = bool(result["recovery_input"] and
                    _resumed(data[pos:],kind))
    return result


def _wifi_rejoined(data):
    ok = "the join is over: status 0, reason 0, 0x0"
    client = re.findall(_XNU+r"XnuWiFi: (macOS joins a network|macOS turns Wi-Fi (?:on|off)|"
                        r"the join is over: .{1,90})$", data, re.M)
    peer = re.findall(r"^RX (VERIFIED hosted WPA2 peer authorized|LINK hosted WPA2 peer disconnected|"
                      r"VERIFIED hosted WPA2 ARP and ICMP replies=3)$",data,re.M)
    join = "macOS joins a network"
    begin = "VERIFIED hosted WPA2 peer authorized"
    echo = "VERIFIED hosted WPA2 ARP and ICMP replies=3"
    def contains(events, sequence):
        return any(events[i:i+len(sequence)] == sequence for i in range(len(events)-len(sequence)+1))
    return (contains(client,[join,ok,"macOS turns Wi-Fi off","macOS turns Wi-Fi on",join,ok]) and
            contains(peer,[begin,echo,"LINK hosted WPA2 peer disconnected",begin,echo]))


def _resumed(data,kind):
    """Require both Linux PM success and fresh, interactive macOS evidence."""
    requests = list(re.finditer(_TS+r"RX PM requested "+kind+"$",data,re.M))
    if len(requests)!=1:
        return False
    segment = re.split(_TS+r"RX PM requested ",data[requests[0].end():],maxsplit=1,flags=re.M)[0]
    park = re.search(_TS+r"RX PM parked cpus=(1|2|4|8|12|16) io=idle storage=flushed round=([1-9]\d*)$",
                     segment,re.M)
    if not park:
        return False
    wake = segment[park.end():]
    clocks = list(re.finditer(_TS+rf"RX PM clock restored round={park[2]}$",wake,re.M))
    if len(clocks)!=1:
        return False
    samples = re.findall(_TS+r"RX PM clock cpu=(\d{1,2}) tsc_ms=-?\d+ boottime_ms=\d+$",
                         wake[:clocks[0].start()],re.M)
    if sorted(map(int,samples))!=list(range(int(park[1]))):
        return False
    rest = wake[clocks[0].end():]
    for next_step in (_TS+rf"RX PM released cpus={park[1]} round={park[2]}$",
                      _TS+rf"RX PM resumed {kind} count=1 devices=present$",
                      _XNU+r"XnuBattery: AC, 76%",_XNU+r"XnuBattery: Battery, 75%"):
        marker=re.search(next_step,rest,re.M)
        if not marker:
            return False
        rest=rest[marker.end():]
    return (f"\nRX PM sent wake {kind}\nRX VERIFIED hosted resume {kind} windowserver=1 power=1\n"
            in data and not re.search(r"panic\(cpu|RX FAIL|XNU cpu\d+ faulted",data))
