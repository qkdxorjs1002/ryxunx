#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Create an allow-listed ryxunx support archive. Never send it anywhere."""
import argparse
from collections import Counter
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import platform
import re
import secrets
import shutil
import stat
import subprocess
import sys
import zipfile

from events import classify, FAILURES, hosted_observations

ROOT = Path(__file__).resolve().parent.parent
MAX_LOG = 6 << 20
DRIVERS = set(("fki rx_stage rx_machine_test rx_pm_test rx_test xnu amdgpu iwlwifi iwlmvm "
               "r8125 r8169 btusb btintel bluetooth nvme nvme_core xhci_pci xhci_hcd "
               "hid_multitouch i2c_hid_acpi i2c_hid_acpi_ext hid_generic usbhid "
               "thunderbolt mac80211_hwsim e1000e virtio_gpu bochs bochs_drm "
               "virtio_net virtio-pci hv_netvsc hci_vhci ac battery acpi_button "
               "i2c_designware_platform i2c_piix4 amdgpu_dm").split())
MODEL = "G1628-04"
PCI = {"1002:150e":"gpu", "8086:2725":"wifi", "10ec:8125":"lan", "15b7:5045":"nvme",
       "1022:151a":"usb", "1022:151b":"usb", "1022:151e":"usb", "1022:151f":"usb",
       "1022:151c":"usb4", "1022:151d":"usb4"}
USB = {"8087:0032":"ble", "258a:000c":"input"}
CLASSES = {"01":"storage", "02":"network", "03":"display", "0c":"bus"}
MAC_APPS = ("WindowServer", "loginwindow", "Finder", "Dock", "launchd", "recoveryosd",
            "Language Chooser", "Installer Progress")
FAMILY = {"Linux":"Linux", "Darwin":"macOS", "Windows":"Windows"}


def number(value, minimum=0, maximum=10**12):
    if isinstance(value, bool) or not re.fullmatch(r"-?[0-9]{1,15}", str(value)):
        return None
    n = int(value)
    return n if minimum <= n <= maximum else None


def choice(value, allowed):
    return value if value in allowed else None


def version(value):
    m = re.match(r"^([0-9]{1,5}(?:\.[0-9]{1,5}){0,3})(?:$|[-+ ])", str(value))
    return m[1] if m else None


def read(path, limit=4096):
    try:
        with path.open("rb") as f:
            return f.read(limit).decode("utf-8", "replace").strip()
    except (OSError, ValueError):
        return ""


def paths(folder, glob="*", limit=128):
    try:
        return sorted(folder.glob(glob))[:limit]
    except OSError:
        return []


def command(args, timeout=8, cwd=None):
    if not shutil.which(args[0]):
        return "tool-missing", ""
    try:
        proc = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, timeout=timeout, cwd=cwd,
                              env=dict(os.environ, LC_ALL="C", LANG="C", GIT_TERMINAL_PROMPT="0"))
        if proc.returncode:
            return "unavailable", ""
        return "ok", proc.stdout[:MAX_LOG].decode("utf-8","replace")
    except subprocess.TimeoutExpired:
        return "timeout", ""
    except OSError:
        return "unavailable", ""


def log_record(origin, status, data, **metadata):
    if status == "ok" and (not data.strip() or data.strip()=="-- No entries --"):
        status = "empty"
    if status == "ok" and not metadata.get("truncated"):
        boot = hosted_observations(data,origin)
        if boot:
            metadata["boot"] = boot
    return {"source": origin, "status": status, **metadata, **classify(data)}


def from_file(path, origin):
    # Do not read devices, FIFOs, link targets or unbounded files.
    try:
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or getattr(info,"st_file_attributes",0) & 0x400:
            return log_record(origin,"not-regular","")
        fd = os.open(path, os.O_RDONLY | getattr(os,"O_BINARY",0) |
                     getattr(os,"O_NOFOLLOW",0) | getattr(os,"O_NONBLOCK",0))
        with os.fdopen(fd,"rb") as f:
            actual = os.fstat(f.fileno())
            if not stat.S_ISREG(actual.st_mode) or not os.path.samestat(info,actual):
                return log_record(origin,"changed","")
            truncated = actual.st_size > MAX_LOG
            if truncated:
                head = f.read(MAX_LOG//2)
                f.seek(-MAX_LOG//2,2)
                # Never splice two unrelated lines into one boot marker.
                data = head.rsplit(b"\n",1)[0] + b"\n" + f.read(MAX_LOG//2).partition(b"\n")[2]
            else:
                data = f.read(MAX_LOG)
        return log_record(origin,"ok",data.decode("utf8","replace"),truncated=truncated)
    except FileNotFoundError:
        return log_record(origin,"missing","")
    except PermissionError:
        return log_record(origin,"permission-denied","")
    except (OSError, ValueError):
        return log_record(origin,"unavailable","")


def driver(path):
    try:
        return choice(os.readlink(path / "driver").rsplit("/",1)[-1],DRIVERS)
    except OSError:
        return None


def linux(host, logs, root=Path("/"), run=command):
    s = root / "sys"
    proc = root / "proc"
    dmi = s / "class/dmi/id"
    model = read(dmi / "product_name")
    cpu = read(proc / "cpuinfo", 8192)
    host["model"] = choice(model, (MODEL, "ryxunx-fki-test"))
    if model == "ryxunx-fki-test":
        host["environment"] = "linux-test-vm"
    elif "microsoft" in read(proc / "sys/kernel/osrelease").lower():
        host["environment"] = "wsl"
    elif "hypervisor" in cpu:
        host["environment"] = "virtual-or-hypervisor"
    host["cpu_vendor"] = next((v for v in ("AuthenticAMD","GenuineIntel") if v in cpu), None)
    host["cpu_match"] = "Ryzen AI 9 HX 370" in cpu
    host["firmware"] = {"efi": (s / "firmware/efi").is_dir(),
                        "acpi": (s / "firmware/acpi").is_dir()}
    host["modules"] = sorted(d for d in DRIVERS if (s / "module" / d).is_dir())
    host["fki"] = {k:number(read(s/"module/rx_machine_test/parameters"/k),-1)
                   for k in ("switches","pages","visited_cpus","platform_cpus","amd_family",
                             "last_usable","pack_percent","linked_major","sleep_cycles","pm_failures")}
    pci = []
    for dev in paths(s/"bus/pci/devices",limit=512):
        ident = read(dev/"vendor")[2:]+":"+read(dev/"device")[2:]
        cls = read(dev/"class")[2:4]
        if ident not in PCI and cls not in CLASSES:
            continue
        entry = {"device":ident if ident in PCI else None,
                 "kind":PCI.get(ident,CLASSES.get(cls)), "driver":driver(dev),
                 "runtime":choice(read(dev/"power/runtime_status"),
                                  ("active","suspended","suspending","resuming","unsupported"))}
        if entry["driver"] == "amdgpu":
            entry["busy_percent"] = number(read(dev/"gpu_busy_percent"),0,100)
            entry["vram_bytes"] = number(read(dev/"mem_info_vram_total"))
        pci.append(entry)
    host["pci"] = pci
    usb = Counter()
    for dev in paths(s/"bus/usb/devices"):
        ident = read(dev/"idVendor")+":"+read(dev/"idProduct")
        if ident in USB:
            usb[ident] += 1
        elif re.fullmatch(r"[a-f0-9]{4}:[a-f0-9]{4}",ident):
            usb["other"] += 1
    host["usb"] = dict(usb)
    host["net"] = []
    for nic in paths(s/"class/net"):
        if read(nic/"type") != "1":
            continue
        kind = "wifi" if (nic/"wireless").exists() or (nic/"phy80211").exists() else (
            "fki" if nic.name == "xnu0" else "ethernet" if (nic/"device").exists() else "virtual")
        if kind == "virtual":
            continue
        host["net"].append({"kind":kind, "driver":driver(nic/"device"),
            "state":choice(read(nic/"operstate"),("up","down","unknown","dormant","lowerlayerdown")),
            "carrier":number(read(nic/"carrier"),0,1), "speed_mbit":number(read(nic/"speed"),0,1000000),
            "rx_errors":number(read(nic/"statistics/rx_errors")),
            "tx_errors":number(read(nic/"statistics/tx_errors"))})
    host["bluetooth_controllers"] = len(paths(s/"class/bluetooth","hci[0-9]*"))
    host["radio"] = [{"kind":choice(read(p/"type"),("wlan","bluetooth","wwan")),
                      "soft_block":number(read(p/"soft"),0,1),"hard_block":number(read(p/"hard"),0,1)}
                     for p in paths(s/"class/rfkill")]
    host["touch"] = {"controller":bool(paths(s/"bus/acpi/devices","NVTK0603:*")),
                     "multitouch":0,"direct":0}
    for dev in paths(s/"class/input","input[0-9]*"):
        flags = read(dev/"capabilities/abs").replace(" ","")
        props = read(dev/"properties").replace(" ","")
        if re.fullmatch("[a-fA-F0-9]{1,32}",flags) and int(flags,16) & (3<<53) == 3<<53:
            host["touch"]["multitouch"] += 1
            if re.fullmatch("[a-fA-F0-9]{1,32}",props) and int(props,16) & 2:
                host["touch"]["direct"] += 1
    host["screens"] = []
    for p in paths(s/"class/drm","card*-*"):
        m = re.fullmatch(r"card[0-9]+-(eDP|HDMI-[AB]|DP|DVI-[DI]|DSI|LVDS|VGA|Virtual)-\d+(?:-\d+)*",p.name)
        if m:
            modes = [x for x in read(p/"modes").splitlines() if re.fullmatch(r"\d{2,5}x\d{2,5}",x)]
            host["screens"].append({"connector":m[1],
                "state":choice(read(p/"status"),("connected","disconnected","unknown")),
                "enabled":choice(read(p/"enabled"),("enabled","disabled")),
                "advertised_modes":list(dict.fromkeys(modes))[:20]})
    host["x11_modes"] = []
    if os.environ.get("DISPLAY"):
        status, data = run(["xrandr","--current"], timeout=3)
        host["x11_query"] = status
        for m in re.finditer(r"^\s+(\d{2,5})x(\d{2,5})[^\n]*?\s(\d{1,3}(?:\.\d{1,3})?)\*",data,re.M):
            host["x11_modes"].append({"w":int(m[1]),"h":int(m[2]),"hz":float(m[3])})
    power = {"supplies":[]}
    for p in paths(s/"class/power_supply"):
        kind = choice(read(p/"type"),("Mains","Battery","USB","USB_C","USB_PD"))
        if kind and read(p/"scope") != "Device":
            power["supplies"].append({"kind":kind,
               "status":choice(read(p/"status"),("Charging","Discharging","Full","Not charging","Unknown")),
               "capacity":number(read(p/"capacity"),0,100), "online":number(read(p/"online"),0,1),
               "voltage_uv":number(read(p/"voltage_now"),0,100000000)})
    power["sleep_modes"] = [k for k in read(s/"power/state").split() if k in ("freeze","standby","mem","disk")]
    power["sleep_selected"] = next((k for k in ("s2idle","shallow","deep") if f"[{k}]" in read(s/"power/mem_sleep")),None)
    power["suspend"] = {k:number(read(s/"power/suspend_stats"/k)) for k in
                        ("success","fail","failed_freeze","failed_suspend","failed_resume")}
    host["power"] = power
    for boot, label in (("0","kernel-current"),("-1","kernel-previous")):
        status, data = run(["journalctl","-k","-b",boot,"-o","short-monotonic","--no-pager","-n","4000"])
        record = log_record(label,status,data)
        if boot == "0" and record["status"] != "ok":
            status,data=run(["dmesg","--color=never"])
            if status == "unavailable":
                status,data=run(["dmesg"])
            if status == "ok":
                record=log_record("dmesg-current",status,data)
        logs.append(record)
    crashes = [p for p in paths(s/"fs/pstore",limit=12)
               if p.name.startswith(("dmesg-","console-"))]
    host["pstore_records"] = len(crashes)
    logs.extend(from_file(p,"firmware-crash") for p in crashes)


# User, computer name and full PnP instance paths never leave PowerShell.
WIN_PROBE = r"""
$ErrorActionPreference='Stop'
$cpu=Get-CimInstance Win32_Processor | Select-Object -First 1
$model=(Get-CimInstance Win32_ComputerSystem).Model
$monitor=Get-CimInstance Win32_VideoController | Where-Object { $_.CurrentHorizontalResolution } |
   Select-Object -First 1
$battery=Get-CimInstance Win32_Battery | Select-Object -First 1
$devices=@(Get-CimInstance Win32_PnPEntity -Filter 'Present=True' | ForEach-Object {
    $key=$null
    if ($_.DeviceID -match '^PCI\\VEN_([0-9a-f]{4})&DEV_([0-9a-f]{4})') {
        $key=($Matches[1]+':'+$Matches[2]).ToLowerInvariant()
    } elseif ($_.DeviceID -match '^USB\\VID_([0-9a-f]{4})&PID_([0-9a-f]{4})') {
        $key=($Matches[1]+':'+$Matches[2]).ToLowerInvariant()
    } elseif ($_.DeviceID -match 'NVTK0603') { $key='NVTK0603' }
    if ($key) { @{key=$key;code=$_.ConfigManagerErrorCode} }
})
@{cpu=($cpu.Name -match 'Ryzen AI 9 HX 370'); model=($model -eq 'G1628-04')
  logical=$cpu.NumberOfLogicalProcessors; cores=$cpu.NumberOfCores; devices=$devices
  width=$monitor.CurrentHorizontalResolution; height=$monitor.CurrentVerticalResolution
  hz=$monitor.CurrentRefreshRate; capacity=$battery.EstimatedChargeRemaining
  battery_state=$battery.BatteryStatus} | ConvertTo-Json -Compress -Depth 4
"""


def windows_mode():
    # WMI reports the panel scanout before rotation on the GPD. Query
    # DEVMODEW separately for the dimensions Windows exposes to apps.
    import ctypes as c
    class Mode(c.Structure):
        _fields_ = [("device",c.c_wchar*32),("versions",c.c_uint16*2),
                    ("size",c.c_uint16),("extra",c.c_uint16),("fields",c.c_uint32),
                    ("position",c.c_int32*2),("rotation",c.c_uint32),("fixed",c.c_uint32),
                    ("print_options",c.c_uint16*5),("form",c.c_wchar*32),
                    ("dpi",c.c_uint16),("bpp",c.c_uint32),("width",c.c_uint32),
                    ("height",c.c_uint32),("flags",c.c_uint32),("hz",c.c_uint32),
                    ("other",c.c_uint32*8)]
    if os.name != "nt":
        return None
    mode = Mode()
    mode.size = c.sizeof(mode)
    if mode.size != 220 or not c.windll.user32.EnumDisplaySettingsW(None,-1,c.byref(mode)):
        return None
    return {"width":number(mode.width,1,16384),"height":number(mode.height,1,16384),
            "hz":number(mode.hz,2,600),"rotation":number(mode.rotation,0,3)}


def windows(host, run=command):
    host["environment"] = "windows-host"
    host["current_display"] = windows_mode()
    powershell = str(Path(os.environ.get("SystemRoot",r"C:\Windows")) /
                     "System32/WindowsPowerShell/v1.0/powershell.exe")
    status, output = run([powershell,"-NoProfile","-NonInteractive","-Command",WIN_PROBE], timeout=25)
    host["inventory"] = status
    if status != "ok":
        return
    try:
        data = json.loads(output)
        if not isinstance(data,dict):
            raise ValueError("not an inventory")
    except ValueError:
        host["inventory"] = "malformed"
        return
    host["model"] = MODEL if data.get("model") is True else None
    host["cpu_match"] = data.get("cpu") is True
    host["cores"] = number(data.get("cores"),1,512)
    host["threads"] = number(data.get("logical"),1,1024)
    host["wmi_scanout"] = {"width":number(data.get("width"),1,16384),
                               "height":number(data.get("height"),1,16384),
                               "hz":number(data.get("hz"),2,600)}
    host["power"] = {"capacity":number(data.get("capacity"),0,100),
                     "win32_battery_status":number(data.get("battery_state"),1,11)}
    known = dict(PCI,**USB)
    known["NVTK0603"] = "touch"
    records = data.get("devices") or []
    host["devices"] = []
    for dev in records if isinstance(records,list) else []:
        if not isinstance(dev,dict):
            continue
        key = dev.get("key")
        if isinstance(key,str) and key in known:
            item = {"device":key,"kind":known[key],"config_error":number(dev.get("code"),0,255)}
            if item not in host["devices"]:
                host["devices"].append(item)


def darwin(host, logs, run=command):
    host["environment"] = "macos-session"
    host["release"] = version(platform.mac_ver()[0])
    status, text = run(["ps","-axo","comm="])
    if status == "ok":
        host["running"] = sorted({Path(p.strip()).name for p in text.splitlines()} & set(MAC_APPS))
    else:
        host["process_query"] = status
    status, text = run(["pmset","-g","batt"])
    level = re.search(r"\b(\d{1,3})%", text)
    host["power"] = {"query":status, "capacity":number(level[1],0,100) if level else None,
                     "ac":True if "AC Power" in text else False if "Battery Power" in text else None}
    status, text = run(["system_profiler","SPDisplaysDataType","-json","-detailLevel","mini"],timeout=12)
    host["screen_query"] = status
    try:
        screens = json.loads(text).get("SPDisplaysDataType",[])
        if not isinstance(screens,list):
            raise ValueError
        host["screens"] = []
        for gpu in screens[:8]:
            for screen in gpu.get("spdisplays_ndrvs",[])[:8]:
                resolution = re.search(r"(\d{2,5})\s*x\s*(\d{2,5})",str(screen.get("_spdisplays_pixels","")))
                hz = re.search(r"@\s*(\d{1,3}(?:\.\d{1,3})?)\s*Hz",str(screen.get("_spdisplays_resolution","")))
                host["screens"].append({"pixels":[int(resolution[1]),int(resolution[2])] if resolution else None,
                    "hz":float(hz[1]) if hz else None,
                    "metal_listed":any("metal" in k.lower() for k in gpu)})
    except (ValueError,TypeError,AttributeError):
        if status == "ok":
            host["screen_query"] = "malformed"
    crash = Path("/Library/Logs/DiagnosticReports")
    for p in paths(crash,"*.panic",6):
        logs.append(from_file(p,"mac-panic"))


def latest(folder, glob):
    files = [p for p in paths(folder, glob, 512) if not p.is_symlink() and p.is_file()]
    try:
        return max(files,key=lambda p:p.stat().st_mtime_ns,default=None)
    except OSError:
        return None


def test_logs(folder):
    # At most one record per source, labelled separately. A stand-alone
    # Darwin log is never evidence of an integrated Linux-hosted session.
    records = []
    for name, source in (("guest.log","linux-vm"), ("guest-kernel.log","linux-vm-kernel"),
                         ("hosted-cpu.log","hosted-cpu"), ("hosted-kernel.log","hosted-kernel"),
                         ("hosted-kc.log","hosted-kc"), ("tahoe-hosted.log","tahoe-hosted"),
                         ("hosted-recovery.log","hosted-recovery"),
                         ("tahoe-bridge.log","tahoe-bridge"),
                         ("venus-fki.log","venus-fki"), ("venus-fki-kernel.log","venus-fki-kernel"),
                         ("desktop.txt","mac-desktop-probe"),
                         ("metal.txt","mac-metal-probe"), ("venus/bridge.log","venus-bridge")):
        if (folder/name).is_file():
            records.append(from_file(folder/name,source))
    for mode in ("raster", "mapped"):
        p = latest(folder, f"venus-vm.{mode}.*.log")
        if p:
            records.append(from_file(p, f"venus-vm-{mode}"))
    if not (folder/"boot").is_symlink():
        for pattern, source in (("*-ovmf-recovery-*.log","standalone-recovery"),
                                ("public-host-*-fileset.*.log","development-amd"),
                                ("public-intel-kvm-*-fileset.*.log","development-intel"),
                                ("*-ovmf-msu-*.log","standalone-install-direct"),
                                ("*-ovmf-apple-*.log","standalone-install-efi"),
                                ("*-ovmf-installed-*.log","standalone-installed"),
                                ("host-ovmf-sample-*.log","installed-sample-amd"),
                                ("intel-kvm-ovmf-sample-*.log","installed-sample-intel"),
                                ("*-ovmf-update-*.log","standalone-update"),
                                ("*-bios*.log","standalone-bios"),
                                ("verify.*/session.log","recovery-test"),
                                ("verify.*/screen.log","recovery-scanout")):
            p = latest(folder/"boot",pattern)
            if p:
                records.append(from_file(p,source))
    return records


def windows_lab(run=command):
    # Limit automatic discovery to this project's Debian WSL lab, without
    # scanning drives, network shares or other distributions.
    status, path = run(["wsl.exe","-d","Debian","--exec","/bin/sh","-lc",
                        "test -d ~/ryxunx-lab/out && realpath ~/ryxunx-lab/out"],timeout=15)
    path = path.strip()
    if status=="ok" and re.fullmatch(r"/home/[a-zA-Z0-9_-]+/ryxunx-lab/out",path):
        return Path(r"\\wsl.localhost\Debian") / path[1:]
    return None


def report(vm=None, extra=(), local_only=False):
    system = platform.system()
    family = FAMILY.get(system,"unknown")
    host = {"system":family,"environment":"unknown",
            "release":version(platform.release()),"logical_cpus":number(os.cpu_count(),1,1024),
            "arch":choice(platform.machine().lower(),("x86_64","amd64","arm64","aarch64"))}
    logs = []
    if family == "Linux":
        linux(host,logs)
    elif family == "Windows":
        windows(host)
    elif family == "macOS":
        darwin(host,logs)
    if not local_only:
        if vm is None and family == "Windows":
            vm = windows_lab()
        if vm is None:
            vm = Path(os.environ["OUT"]) if os.environ.get("OUT") else ROOT/"build"
            if not vm.is_dir() and (Path.home()/"ryxunx-lab/out").is_dir():
                vm = Path.home()/"ryxunx-lab/out"
        if vm.is_dir():
            logs.extend(test_logs(vm))
        else:
            logs.append(log_record("test-directory","missing",""))
    for p in extra:
        logs.append(from_file(p,"manual"))
    rev=read(ROOT/"REVISION",64)
    if not rev and (ROOT/".git").exists():
        status, raw = command(["git","rev-parse","--verify","HEAD"],cwd=ROOT,timeout=3)
        rev = raw.strip() if status=="ok" else None
    if not re.fullmatch(r"[a-f0-9]{40}", rev or ""):
        rev = None
    return {"schema":1,"time_utc":datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "source_revision":rev,"system":host,"evidence":logs}


def summary(doc):
    host = doc["system"]
    lines = ["ryxunx 진단",doc["time_utc"],
             f'{host["system"]} / {host["arch"]} / {host["environment"]}',
             "소스 " + (doc["source_revision"] or "확인 불가"), "",
             "각 기록은 따로 판독합니다. 복구 화면과 설치된 데스크톱은 별개입니다.",
             "값이 null이면 확인하지 못한 항목입니다.", ""]
    for i, ev in enumerate(doc["evidence"],1):
        lines.append(f'{i}. {ev["source"]}  [{ev["status"]}]')
        issues = [f"{k} × {v}" for k,v in ev["counts"].items() if k in FAILURES]
        if issues:
            lines.append("  확인할 항목  " + ", ".join(issues))
        if ev.get("truncated"):
            lines.append("  로그가 커서 앞뒤 일부만 분석했습니다. 줄 번호는 분석한 구간 기준입니다.")
        if ev["first_issue"]:
            lines.append(f'  첫 이상 신호  {ev["first_issue"]["event"]}  (줄 {ev["first_issue"]["line"]})')
        if ev["counts"].get("xnu.crypto_init_error"):
            lines.append("  XNU 메모리 맵 초기화가 멈췄고 암호 서비스가 등록되지 않았습니다.")
            lines.append("  Mac에서 KDK와 대상 볼륨의 빌드 일치 여부 및 corecrypto 포함 여부를 확인하세요.")
        if ev["counts"].get("xnu.platform_driver_error"):
            lines.append("  IOKit이 ACPI 플랫폼 드라이버를 찾지 못했습니다.")
            lines.append("  사용한 커널의 종류와 가상 펌웨어의 CPU 표, 플랫폼 드라이버의 연결 여부를 확인하세요.")
        counts = ev["counts"]
        boot = ev.get("boot")
        if boot:
            lines.append("  연속으로 확인한 부팅 단계  " + boot["chain"])
            if boot["failure"]:
                lines.append("  다음 확인 지점  " + boot["failure"])
            if boot.get("windowserver_crashes"):
                lines.append(f"  WindowServer가 비정상 종료됐습니다. 종료 횟수 {boot['windowserver_crashes']}회")
            if boot.get("power_sequence"):
                lines.append("  전원 전환 확인  배터리 → 충전 → 배터리")
            if boot.get("touch_sequence"):
                lines.append("  두 접점의 입력과 해제를 IOHID에서 확인했습니다.")
            if boot.get("recovery_input"):
                lines.append("  복구판에서 언어 선택 화면, 키보드 및 포인터 반응을 확인했습니다.")
                lines.append("  이 결과에는 설치된 macOS의 로그인과 데스크톱이 포함되지 않습니다.")
                if counts.get("hosted.usb_hotplug"):
                    lines.append("  추가한 가상 USB 마우스와 이를 분리한 뒤의 기존 마우스가 화면에서 움직였습니다.")
                if counts.get("hosted.absolute_touch"):
                    lines.append("  터치 위치가 복구 화면의 실제 포인터 좌표와 일치했습니다.")
                if counts.get("hosted.touch_selection"):
                    lines.append("  한 손가락으로 목록의 선택 항목을 바꿨습니다.")
            if boot.get("lan_echo"):
                lines.append("  가상 유선망에서 macOS의 ICMP 응답을 세 번 확인했습니다.")
            if boot.get("wifi_echo"):
                lines.append("  가상 Wi-Fi에서 WPA2 연결과 macOS의 ICMP 응답을 확인했습니다.")
                if boot.get("wifi_rejoin"):
                    lines.append("  Wi-Fi를 껐다 켠 후 같은 시험망에서 재인증과 패킷 왕복을 확인했습니다.")
            elif boot.get("wifi_scan"):
                lines.append("  macOS가 가상 AP를 검색했습니다. 연결 후 송수신은 아직 확인되지 않았습니다.")
            if boot.get("hci_advertising"):
                lines.append("  가상 BLE 광고가 FKI에 전달됐습니다. CoreBluetooth 앱의 동작은 별도 확인 대상입니다.")
            if boot.get("att_peer"):
                lines.append("  BLE 시험 기기가 연결을 수락하고 배터리 읽기에 응답한 뒤 알림을 보냈습니다.")
            for kind,label in (("s2idle","대기 모드"),("deep","S3")):
                if boot.get("resume_"+kind):
                    lines.append(f"  {label} 복귀 후 같은 macOS 복구 세션에서 입력과 전원 변화를 확인했습니다.")
        if counts.get("hosted.linux"):
            milestones = (("hosted.overlay","임시 디스크"), ("hosted.handoff","XNU 진입"),
                          ("hosted.driver","IOKit"), ("hosted.apfs","서명 루트"),
                          ("xnu.launchd","launchd"), ("hosted.startup","초기 부팅 종료"),
                          ("xnu.windowserver","WindowServer 생성"))
            found = [title for name,title in milestones if counts.get(name)]
            if found:
                lines.append("  이 부팅 기록에서 확인한 항목  " + ", ".join(found))
            if counts.get("hosted.rename_error"):
                lines.append("  파일 교환 뒤 잠금이 남았습니다. XNU와 설치본의 Sandbox 알림 규약을 확인하세요.")
            if counts.get("hosted.sandbox_error"):
                lines.append("  Sandbox 초기화에 실패했습니다. 설치본과 보안 확장 빌드를 대조하세요.")
            if counts.get("hosted.recovery_tmpfs_error"):
                lines.append("  복구용 커널 모음에 tmpfs가 없습니다. 대상 빌드의 확장 목록을 확인하세요.")
            if counts.get("hosted.pm_abort"):
                lines.append("  절전 준비를 취소했습니다. CPU 정지와 디스크·그래픽 요청 대기 여부를 확인하세요.")
            if counts.get("hosted.gpu_context"):
                lines.append("  XNU에서 Venus 그래픽 컨텍스트를 만들었습니다. 앱의 Metal 가속은 별도 검사 대상입니다.")
            if counts.get("hosted.wifi") and not counts.get("hosted.wifi_scan"):
                lines.append("  Wi-Fi 채널 정보를 받았습니다. 주변망 검색과 연결 성공은 확인되지 않았습니다.")
            if counts.get("hosted.hci") and not counts.get("hosted.hci_rx"):
                lines.append("  가상 HCI 전송 경로를 열었습니다. macOS의 BLE 통신은 확인되지 않았습니다.")
        if counts.get("efi.handoff") and not counts.get("xnu.darwin"):
            lines.append("  EFI 인계 후 Darwin 배너가 없습니다. 가상 CPU와 초기 커널 실행부터 확인하세요.")
        if counts.get("venus.fki_done") and counts.get("venus.fki_msl")==3:
            lines.append("  가상 Venus에서 Metal 셰이더의 계산·색상 대조를 세 번 마쳤습니다.")
            lines.append("  macOS 앱과 WindowServer 전체 경로는 별도 검사 대상입니다.")
        if counts.get("xnu.image4_error") or counts.get("xnu.amfi_error"):
            lines.append("  신뢰 캐시 초기화에 필요한 AppleImage4 또는 AMFI 인터페이스가 없습니다.")
            lines.append("  같은 빌드로 만든 Intel 커널 모음에 두 드라이버가 있는지 확인하세요.")
        if counts.get("efi.console_error"):
            lines.append("  Apple EFI에서 콘솔 모드를 읽지 못했습니다. 펌웨어의 Console Control을 확인하세요.")
        if counts.get("installer.signal_error"):
            lines.append("  설치 보조 프로세스가 비정상 종료됐습니다. 진행 창이 남아 있어도 설치 완료로 볼 수 없습니다.")
        if counts.get("installer.constraint_error"):
            lines.append("  macOS가 업데이트 서비스의 실행 조건을 거부했습니다. 원본 EFI 시동 경로와 설치 파일을 확인하세요.")
        if counts.get("xnu.dsmos_smc_error"):
            lines.append("  DSMOS가 SMC 응답을 거부했습니다. 가상화 환경의 SMC 지원 여부를 확인하세요.")
        elif counts.get("xnu.dsmos_wait") and not counts.get("xnu.dsmos_registered"):
            lines.append("  DSMOS를 기다린 뒤 등록됐다는 기록이 없습니다. 로그가 끝까지 수집됐는지 확인하세요.")
            lines.append("  정상 시스템에서 화면이 멈췄다면 가상 하드웨어와 펌웨어 구성을 확인하세요.")
        if ev["last_events"]:
            lines.append("  마지막 기록  " + " → ".join(e["event"] for e in ev["last_events"][-5:]))
    lines.extend(["","상세한 장치 상태와 횟수는 report.json에 있습니다.",
                  "이 묶음에는 원본 로그와 화면이 포함되지 않습니다. 공유 전에 내용을 확인하세요."])
    return "\n".join(lines)+"\n"


def archive(doc, directory):
    target = directory.expanduser().resolve()
    if target == ROOT or ROOT in target.parents:
        raise ValueError("choose a private output directory outside the repository")
    target.mkdir(mode=0o700,parents=True,exist_ok=True)
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%SZ")
    dest = target / f"ryxunx-{stamp}-{secrets.token_hex(4)}.zip"
    fd = os.open(dest, os.O_CREAT | os.O_EXCL | os.O_WRONLY | getattr(os,"O_BINARY",0),0o600)
    try:
        with os.fdopen(fd, "wb") as output, zipfile.ZipFile(output, "w") as z:
            for name, data in (("summary.txt",summary(doc)),
                               ("report.json", json.dumps(doc,ensure_ascii=False,indent=2)+"\n")):
                item=zipfile.ZipInfo(name)
                item.create_system = 3
                item.external_attr = (stat.S_IFREG | 0o600)<<16
                z.writestr(item,data.encode("utf-8"),compress_type=zipfile.ZIP_DEFLATED)
    except BaseException:
        dest.unlink(missing_ok=True)
        raise
    return dest


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--vm",type=Path,help="ryxunx build output directory")
    mode.add_argument("--local-only",action="store_true",help="do not search for build/test logs")
    cli.add_argument("--log",type=Path,action="append",default=[],help="additional serial log (repeatable)")
    cli.add_argument("--output",type=Path,default=Path.home()/"ryxunx-diagnostics")
    cli.add_argument("--preview",action="store_true",help="show filtered JSON without writing a file")
    args = cli.parse_args()
    if len(args.log)>12:
        cli.error("up to 12 additional logs per archive")
    doc=report(args.vm,args.log,args.local_only)
    if args.preview:
        print(json.dumps(doc,ensure_ascii=True,indent=2))
        return
    try:
        path=archive(doc,args.output)
    except (OSError,ValueError) as exc:
        cli.error(f"cannot create private ZIP ({type(exc).__name__}). Check path and permissions")
    print(path)


if __name__=="__main__":
    main()
