#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Launch the project's visible Linux/FKI tests using the local Debian WSL lab."""
import argparse
import os
import re
from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[1]
WSL=["wsl.exe","-d","Debian"]

# Fixed commands only. All project paths and arguments reach the normal
# user's bash only after setpriv. CFS quota covers every QEMU thread and
# is shared by concurrently launched VMs. No change to global WSL limits.
LIMIT = """set -eu
g=/sys/fs/cgroup/ryxunx-vm
test -d "$g" || /usr/bin/mkdir -p "$g"
test -w "$g/cpu.max" || { echo 'WSL cgroup v2 CPU control unavailable' >&2; exit 1; }
printf '%d 20000\\n' "$1" > "$g/cpu.max"
echo 0 > "$g/cgroup.procs"
shift
exec /usr/bin/setpriv "$@"
"""


def limited(drop, percent):
    if not (type(percent) is int and 10 <= percent <= 400):
        raise ValueError("Use 10 to 400 percent of one logical processor")
    if drop[0] != "/usr/bin/setpriv":
        raise ValueError("Missing privilege drop")
    return WSL + ["-u","root","--exec","/bin/sh","-c",LIMIT,"ryxunx",
                  str(percent*200),*drop[1:],"/usr/bin/nice","-n","12"]


def probe(*args):
    return subprocess.check_output(WSL+["--exec",*args],cwd=ROOT,timeout=30,
                                   stderr=subprocess.DEVNULL).decode("utf8").strip()


def identity(uid,gid,kvm,group):
    if not (uid.isdecimal() and gid.isdecimal() and int(uid)>0 and int(gid)>0):
        raise ValueError("Debian must have an unprivileged default user")
    if not kvm.isdecimal() or int(kvm)<=0 or group.split(":")[:3] != ["kvm","x",kvm]:
        raise ValueError("Expected /dev/kvm to belong to group kvm")
    return ["/usr/bin/setpriv","--reuid="+uid,"--regid="+gid,"--groups="+kvm,
            "--no-new-privs","--reset-env"]


def main():
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument("mode",nargs="?",choices=("linux","portrait","check","probe","setup","media","media-check",
                                              "installer","installer-check","attach-installer","development",
                                              "gpu-build","gpu","gpu-map","gpu-air","gpu-air-build","gpu-drm",
                                              "tahoe","tahoe-save","tahoe-fork","tahoe-status",
                                              "tahoe-msu","tahoe-start","tahoe-verify","hosted-cpu",
                                              "hosted-kernel","hosted-kc","hosted-recovery","tahoe-hosted"),default="linux")
    cli.add_argument("--native-cpu",action="store_true",
                     help="run the disposable installed-system test on the host CPU profile")
    cli.add_argument("--checkpoint", help="name printed by tahoe-save")
    cli.add_argument("--trial", help="branch name printed by tahoe-fork")
    cli.add_argument("--cpu-percent",type=int,default=0,help="Shared VM quota, 100 = one logical CPU. Default 0 skips the quota.")
    cli.add_argument("--kc-data",action="store_true",help="also read the local Intel KC as non-executable data")
    cli.add_argument("--mirror",action="store_true",help="verify a second KMS output at 1920x1080")
    cli.add_argument("--right-up",action="store_true",help="use the physical 1600x2560 panel orientation in the hosted VM")
    cli.add_argument("--drivers",action="store_true",help="test GPD Linux modules and privately cached Debian firmware in the VM")
    cli.add_argument("--open-xnu",nargs=2,metavar=("RUN_ID","SHA256"),
                     help="bind a locally decrypted open XNU test build to this VM")
    cli.add_argument("--local-xnu", metavar="SHA256", help="test a local development kernel built on your Mac")
    cli.add_argument("--collection", metavar="SHA256", help="private hosted x86 BootKC digest")
    cli.add_argument("--vcpus", type=int, choices=(1,2,4,8,12,16), help="CPUs assigned to hosted XNU inside the 24-vCPU guest")
    cli.add_argument("--observe-seconds", type=int, choices=(180,600,1200),
                     help="XNU observation time for a disposable system or recovery test")
    cli.add_argument("--sleep-test",choices=("s2idle","deep","both"),
                     help="test ACPI sleep and macOS input after wake in the recovery guest")
    cli.add_argument("--frameworks",action="store_true",
                     help="offer the local Intel API probe on the isolated recovery link")
    cli.add_argument("--uart-profile",action="store_true",
                     help="compare upstream's Intel notebook UART transport in recovery")
    cli.add_argument("--venus",action="store_true",help="connect the hosted guest to the local Radeon 890M via Venus")
    cli.add_argument("--metallib",metavar="SHA256",help="use the privately compiled ryxunx.metal library")
    cli.add_argument("--tcg",action="store_true",help="use QEMU CPU emulation instead of KVM")
    args=cli.parse_args()
    if args.mode=="tahoe-fork":
        if not args.checkpoint or not re.fullmatch(r"checkpoint\.[a-z0-9_]{8}", args.checkpoint):
            cli.error("tahoe-fork needs --checkpoint checkpoint.<name>")
    elif args.checkpoint is not None:
        cli.error("--checkpoint is for tahoe-fork")
    if args.native_cpu and args.mode!="tahoe-verify":
        cli.error("--native-cpu is only for the disposable installed-system test")
    if args.trial is not None and (args.mode not in ("tahoe-msu","tahoe-start","tahoe-save","tahoe-fork","tahoe-status","tahoe-verify","tahoe-hosted")
                                   or not re.fullmatch(r"trial\.[a-z0-9_]{8}", args.trial)):
        cli.error("--trial requires a private trial name and a Tahoe disk or startup mode")
    if args.right_up and args.mode not in ("tahoe-hosted","hosted-recovery"):
        cli.error("--right-up requires a Linux-hosted macOS guest")
    if args.mirror and args.mode not in ("linux","portrait","check","gpu-air","tahoe-hosted","hosted-recovery"):
        cli.error("a second scanout requires a Linux/FKI VM test")
    if args.drivers and args.mode not in ("linux","portrait","check","gpu-air"):
        cli.error("the GPD devices profile requires a Linux/FKI VM test")
    if args.open_xnu and (args.mode not in ("linux","portrait","check","development","gpu-air","gpu-drm") or
            args.kc_data or args.tcg or not re.fullmatch("[1-9][0-9]{0,19}",args.open_xnu[0])
            or not re.fullmatch("[a-f0-9]{64}",args.open_xnu[1])):
        cli.error("--open-xnu needs a run number and SHA-256 in a KVM Linux or development test")
    if args.local_xnu is not None and (args.open_xnu or args.tcg or args.kc_data or
            args.mode not in ("linux","portrait","check","development","gpu-air","gpu-drm","hosted-kernel") or
            not re.fullmatch("[a-f0-9]{64}",args.local_xnu)):
        cli.error("--local-xnu needs a single local SHA-256 in a KVM Linux or development test")
    if args.mode in ("development","gpu-drm") and not (args.open_xnu or args.local_xnu):
        cli.error(args.mode+" needs an open or local XNU build")
    if args.metallib is not None and (args.mode not in ("gpu-air","gpu-drm") or
                                      not re.fullmatch("[0-9a-f]{64}",args.metallib)):
        cli.error("--metallib needs the SHA-256 of a local shader in gpu-air or gpu-drm")
    if args.mode in ("installer","installer-check","attach-installer","media","media-check") and (args.kc_data or args.tcg):
        cli.error("media preparation takes no VM options")
    if args.mode.startswith("gpu") and (args.tcg or args.kc_data):
        cli.error("GPU tests use KVM and do not accept a kernel collection")
    if args.mode=="setup" and (args.tcg or args.kc_data):
        cli.error("setup takes no VM options")
    if args.mode=="hosted-cpu" and (args.tcg or args.kc_data):
        cli.error("hosted-cpu requires KVM and takes no system images")
    if args.mode=="hosted-kernel" and not args.local_xnu:
        cli.error("hosted-kernel needs --local-xnu and a hosted build")
    if args.mode=="tahoe-hosted" and not args.trial:
        cli.error("tahoe-hosted needs an installed trial")
    if args.vcpus and args.mode not in ("hosted-kc", "tahoe-hosted","hosted-recovery"):
        cli.error("--vcpus requires a Linux-hosted collection")
    if args.observe_seconds and args.mode not in ("tahoe-hosted","hosted-recovery"):
        cli.error("--observe-seconds requires a disposable hosted macOS guest")
    if args.sleep_test and args.mode!="hosted-recovery":
        cli.error("--sleep-test is restricted to the isolated recovery image")
    if args.frameworks and args.mode!="hosted-recovery":
        cli.error("--frameworks is restricted to the isolated recovery image")
    if args.uart_profile and args.mode!="hosted-recovery":
        cli.error("--uart-profile is restricted to the isolated recovery image")
    if args.venus and args.mode not in ("tahoe-hosted","hosted-recovery"):
        cli.error("--venus requires a Linux-hosted macOS guest")
    if args.mode in ("hosted-kc","tahoe-hosted","hosted-recovery"):
        if args.tcg or args.kc_data or not re.fullmatch("[a-f0-9]{64}", args.collection or ""):
            cli.error("hosted BootKC requires KVM and --collection with one private digest")
    elif args.collection is not None:
        cli.error("--collection requires a Linux-hosted collection boot")
    if args.mode in ("tahoe","tahoe-msu","tahoe-start","tahoe-verify") and (args.tcg or args.kc_data):
        cli.error("Tahoe uses the private Intel images under KVM")
    if args.mode in ("tahoe-save","tahoe-fork","tahoe-status") and (args.tcg or args.kc_data or args.cpu_percent):
        cli.error("offline disk operations take no VM options")
    if os.name!="nt":
        cli.error("Run from Windows. Native Linux uses bash tools/check.sh --vm.")
    try:
        uid, gid = probe("/usr/bin/id","-u"), probe("/usr/bin/id","-g")
        if not uid.isdecimal() or int(uid)==0:
            cli.error("Set an ordinary Debian default user")
        command=WSL+["--exec"]
        if args.mode=="setup":
            return subprocess.run(command+["/bin/bash","tools/wsl-setup.sh"],cwd=ROOT).returncode
        is_vm=args.mode not in ("gpu-build","gpu-air-build","media","media-check","installer",
                                "installer-check","attach-installer","tahoe-save","tahoe-fork","tahoe-status")
        if is_vm and not args.tcg:
            kvm = probe("/usr/bin/stat","-c","%g","/dev/kvm")
            drop = identity(uid,gid,kvm,probe("/usr/bin/getent","group","kvm"))
            if args.cpu_percent:
                command=limited(drop,args.cpu_percent)
                print(f"WSL shared VM limit {args.cpu_percent}% of one CPU", flush=True)
            elif subprocess.run(command+["/usr/bin/test","-w","/dev/kvm"],cwd=ROOT).returncode:
                command=WSL+["-u","root","--exec"]+drop
        elif is_vm and args.cpu_percent:
            if not gid.isdecimal() or int(gid)==0:
                raise ValueError("Use a non-root group")
            drop=["/usr/bin/setpriv","--reuid="+uid,"--regid="+gid,"--clear-groups",
                  "--no-new-privs","--reset-env"]
            command=limited(drop,args.cpu_percent)
        if args.mirror or args.drivers or args.trial or args.checkpoint or args.metallib or args.mode=="tahoe-verify" or args.collection:
            command+=["/usr/bin/env"]
            if args.collection:
                command+=["RX_VCPUS="+str(args.vcpus or 1)]
            if args.observe_seconds:
                command+=["RX_OBSERVE_SECONDS="+str(args.observe_seconds)]
            if args.sleep_test:
                command+=["RX_SLEEP_TEST="+args.sleep_test]
            if args.frameworks:
                command+=["RX_FRAMEWORK_TEST=1"]
            if args.uart_profile:
                command+=["RX_UART_PROFILE=1"]
            if args.metallib:
                command+=["RX_MSL_SHA="+args.metallib]
            if args.mode=="tahoe-verify":
                command+=["RX_NATIVE_CPU="+str(int(args.native_cpu))]
            if args.trial:
                command+=["RX_TRIAL="+args.trial]
            if args.venus:
                command+=["RX_HOSTED_VENUS=1"]
            if args.checkpoint:
                command+=["RX_CHECKPOINT="+args.checkpoint]
            if args.mirror:
                command+=["RX_MIRROR=1"]
            if args.right_up:
                command+=["RX_RIGHT_UP=1"]
            if args.drivers:
                command+=["RX_DRIVERS=1"]
        source="local" if args.local_xnu else "open" if args.open_xnu else "kc" if args.kc_data else "fixture"
        if args.collection:
            source="hosted"
        command+=["/bin/bash","tools/wsl-lab.sh",args.mode,"tcg" if args.tcg else "kvm",source]
        if args.local_xnu:
            command.append(args.local_xnu)
        if args.collection:
            command.append(args.collection)
        if args.open_xnu:
            command+=args.open_xnu
        return subprocess.run(command,cwd=ROOT).returncode
    except (OSError,ValueError,subprocess.SubprocessError) as exc:
        cli.error(f"Debian or KVM unavailable ({type(exc).__name__}). See docs/windows.ko.md.")


if __name__=="__main__":
    raise SystemExit(main())
