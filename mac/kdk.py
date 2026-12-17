#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build and inspect development-only Intel collections in a private directory.

No installs, host volume edits, NVRAM changes or credential handling. No
package is uploaded. The operator obtains and installs the KDK beforehand.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TAG = "12377.121.6"
TARGET = "26.5"
RELEASE = "25F71"
DARWIN = "25.5.0"
KIT_NAME = re.compile(r"KDK_26\.5_(25F[0-9]+[a-z]?)\.kdk")
KERNEL_VERSION = re.compile(rb"Darwin Kernel Version ([0-9.]+):[^\0\n]{0,240}/(DEVELOPMENT|RELEASE)_X86_64")
NEEDED = ("com.apple.kernel", "com.apple.kec.corecrypto", "com.apple.security.AppleImage4",
          "com.apple.driver.AppleMobileFileIntegrity", "com.apple.filesystems.apfs")


def check(ok, msg):
    if not ok:
        raise ValueError(msg)


def read(path, maximum=128 << 20):
    check(path.is_file() and 0 < path.stat().st_size <= maximum, f"Missing or oversized file: {path}")
    return path.read_bytes()


def choose(kit, kits=Path("/Library/Developer/KDKs")):
    if kit:
        found = [kit.expanduser().resolve()]
    else:
        found = [p for p in kits.glob("KDK_26.5_*.kdk") if p.is_dir() and KIT_NAME.fullmatch(p.name)]
        release = kits/f"KDK_{TARGET}_{RELEASE}.kdk"
        if release in found:
            found = [release]
    check(len(found) == 1, "Specify exactly one installed 26.5 kit with --kdk")
    path = found[0].resolve()
    match = KIT_NAME.fullmatch(path.name)
    check(match and (path/"System/Library").is_dir(), "Expected KDK_26.5_25F….kdk")
    return path, match[1]


def check_volume(volume, build):
    check(not any(p.suffix.lower() == ".kdk" for p in (volume, *volume.parents)),
          "The KDK is not a complete target system volume")
    p = volume/"System/Library/CoreServices/SystemVersion.plist"
    info = plistlib.loads(read(p, 1 << 20))
    check(info.get("ProductVersion") == TARGET and info.get("ProductBuildVersion") == build,
          f"The target root must be Tahoe {TARGET} {build}. Select it with --volume.")
    check((volume/"System/Library/Extensions").is_dir(), "Missing extension repository")
    init = volume/"sbin/launchd"
    check(volume in init.resolve().parents, "The target launchd must belong to this volume")
    executable = intel_slice(read(init, 32 << 20))
    check(struct.unpack_from("<I", executable, 12)[0] == 2, "Expected an Intel launchd executable")


def check_compiler():
    """Read the target object without running Intel code on the host."""
    supplied = os.environ.get("RX_SDKROOT")
    target_flags = []
    if supplied:
        sdk = Path(supplied).expanduser().resolve()
        meta = plistlib.loads(read(sdk/"SDKSettings.plist", 2 << 20))
        version = meta.get("Version", "")
        check(isinstance(version, str) and re.fullmatch(r"26\.[0-9]+(\.[0-9]+)?", version) and
              (sdk/"System/Library/Frameworks/Kernel.framework").is_dir(),
              "Expected an original macOS 26.x SDK including kernel headers")
        target_flags = ["-isysroot", str(sdk)]
    else:
        version = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-version"],
                                          text=True).strip()
    check(version.startswith("26."), f"Select macOS SDK 26.x with DEVELOPER_DIR (found {version})")
    source = b"#ifndef __x86_64__\n#error Intel target required\n#endif\nint rx_probe(void){return 0;}\n"
    with tempfile.TemporaryDirectory(prefix="ryxunx-arch-") as temp:
        obj = Path(temp)/"target.o"
        subprocess.run(["xcrun", "--sdk", "macosx", "clang", "-arch", "x86_64", *target_flags, "-ffreestanding",
                        "-Werror", "-x", "c", "-c", "-", "-o", str(obj)], input=source, check=True)
        data = intel_slice(read(obj, 1 << 20))
        check(struct.unpack_from("<I", data, 12)[0] == 1, "Expected Intel MH_OBJECT")
    print(f"RX COMPILER host={platform.machine()} target=x86_64 sdk={version} object=verified")


def intel_slice(data):
    check(len(data) >= 32, "Short kernel")
    if data[:4] in (b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
        wide = data[3] == 0xbf
        fmt = struct.Struct(">IIQQII" if wide else ">IIIII")
        n, = struct.unpack_from(">I", data, 4)
        check(0 < n <= 32 and 8+n*fmt.size <= len(data), "Invalid universal header")
        hits = []
        for j in range(n):
            cpu, _, off, length, *_ = fmt.unpack_from(data, 8+j*fmt.size)
            if cpu == 0x1000007:
                check(8+n*fmt.size <= off and off+length <= len(data), "Invalid x86_64 bounds")
                hits.append(data[off:off+length])
        check(len(hits) == 1, "Expected one Intel kernel slice")
        data = hits[0]
    check(len(data) >= 32 and struct.unpack_from("<II", data) == (0xfeedfacf, 0x1000007),
          "Missing x86_64 Mach-O")
    return data


def kit_kernel(kit):
    errors = []
    for name in ("kernel.development", "kernel", "kernel.release"):
        path = kit/"System/Library/Kernels"/name
        if not path.is_file():
            continue
        try:
            data = intel_slice(read(path, 384 << 20))
            ident = KERNEL_VERSION.search(data)
            check(ident and ident[1].decode() == DARWIN, "Unexpected Darwin version")
            check(re.search(rb"xnu(?:_development)?-" + re.escape(TAG.encode()) + rb"(?:~|/|-)", ident[0]),
                  "KDK kernel source revision does not match the public tag")
            return path
        except ValueError as problem:
            errors.append(str(problem))
    raise ValueError("No matching Intel reference kernel in the KDK. " + " ".join(errors))


def headers(kit, supplied=None):
    framework = kit/"System/Library/Frameworks/Kernel.framework"
    candidates = ([Path(supplied).resolve()] if supplied else []) + [
        framework/"PrivateHeaders", framework/"Versions/A/PrivateHeaders",
        framework/"PrivateHeaders/platform", framework/"Versions/A/PrivateHeaders/platform",
        framework/"Headers", kit/"usr/local/include/kernel", kit/"usr/local/include",
        kit/"System/Library/KernelSupport"]
    groups = {"TrustCache": ("API.h",),
              "CodeSignature": ("Entitlements.h",),
              "CoreEntitlements/V2": ("API.h", "Kernel.h")}
    result = {}
    for group, files in groups.items():
        for directory in candidates:
            if all((directory/group/f).is_file() for f in files):
                result[group] = directory/group
                break
    # KDK 25F71 splits V2 between the SDK payload (API) and KernelSupport.
    if "CoreEntitlements/V2" not in result:
        api = framework/"Versions/A/PrivateHeaders/platform/CoreEntitlements/V2"
        impl = kit/"System/Library/KernelSupport/CoreEntitlements/V2"
        if (api/"API.h").is_file() and (impl/"Kernel.h").is_file():
            result["CoreEntitlements/V2"] = api
    return result


def collection_ids(path):
    data = intel_slice(read(path, 1 << 30))
    typ, n, size = struct.unpack_from("<III", data, 12)
    check(typ == 12 and 0 < n <= 65536 and size <= len(data)-32, "Not an Intel fileset")
    end = size+32
    pos = 32
    members = set()
    for _ in range(n):
        check(pos+8 <= end, "Short collection command")
        cmd, length = struct.unpack_from("<II", data, pos)
        check(length >= 8 and length % 8 == 0 and pos+length <= end, "Bad collection command size")
        if cmd == 0x80000035:
            check(length >= 32, "Short fileset entry")
            offset, name = struct.unpack_from("<QI", data, pos+16)
            check(32 <= name < length and end <= offset <= len(data)-32, "Invalid member location")
            key = data[pos+name:pos+length]
            check(b"\0" in key, "Unterminated member ID")
            key = key.split(b"\0", 1)[0].decode("ascii")
            check(key and key not in members, "Empty or duplicate member ID")
            check(struct.unpack_from("<II", data, offset) == (0xfeedfacf, 0x1000007),
                  "Incompatible collection member")
            members.add(key)
        pos += length
    check(pos == end, "Bad command count")
    return members


def command(kit, volume, kernel, output):
    return ["/usr/bin/kmutil", "create", "--arch", "x86_64", "--authentication",
            "--kdk", str(kit), "--volume-root", str(volume),
            "--new", "boot", "sys", "--boot-path", str(output/"BootKernelExtensions.kc"),
            "--system-path", str(output/"SystemKernelExtensions.kc"),
            "--no-variant-extension", "--variant-suffix", "development",
            "--kernel", str(kernel),
            "--elide-identifier", "com.apple.driver.AppleIntelTGLGraphicsFramebuffer"]


def digest(file):
    h = hashlib.sha256()
    with file.open("rb") as f:
        for part in iter(lambda: f.read(1 << 20), b""):
            h.update(part)
    return h.hexdigest()


def development_kernel(kernel, *, hosted=False):
    check(not kernel.name.startswith("kernel.compile-check"), "Compile-check kernel not accepted")
    data = intel_slice(read(kernel))
    check((b"_xnulinux_host\0" in data) == hosted, "Expected a different XNU machine interface")
    check(b"ryxunx-diskless-only" not in data and b"_rx_provider_ready" not in data,
          "The diskless open provider cannot be used with a KDK collection")
    version = KERNEL_VERSION.search(data)
    check(struct.unpack_from("<I", data, 12)[0] == 2 and version and
          version[1].decode() == DARWIN and version[2] == b"DEVELOPMENT",
          "Expected a compatible Intel DEVELOPMENT kernel")
    revision = re.search(rb"xnu(?:_development)?-([0-9.]+)(?:~|/|-)", version[0])
    check(not revision or revision[1].decode() == TAG,
          "Intel development kernel names a different XNU tag")


def run(args):
    check(sys.platform == "darwin" and os.geteuid() != 0,
          "Run as your regular account on the Mac")
    check(os.environ.get("GITHUB_ACTIONS") != "true", "Local KDK workflow only")
    kit, build = choose(args.kdk or (Path(os.environ["KDKROOT"]) if os.environ.get("KDKROOT") else None))
    reference = kit_kernel(kit)
    includes = headers(kit, args.headers)
    print(f"Reference {TARGET} {build}, Darwin {DARWIN}, xnu-{TAG}, {reference.name} x86_64")
    for name in ("TrustCache", "CodeSignature", "CoreEntitlements/V2"):
        print(name, "present" if name in includes else "not found in kit or --headers")
    volume = args.volume.expanduser().resolve()
    issues = []
    hosted = getattr(args, "hosted", None)
    check(not hosted or args.action == "build", "--hosted is only for the local build action")
    if args.action in ("check", "collection"):
        try:
            check(volume != kit and kit not in volume.parents,
                  "The KDK is not a complete target system volume")
            check_volume(volume, build)
        except (ValueError, OSError) as err:
            issues.append(str(err))
    tools = ("xcrun", "xcodebuild", "cmake", "ninja", "git", "make", "ditto", "kmutil")
    missing = [name for name in tools if not shutil.which(name)]
    if missing:
        issues.append("Missing tools: " + ", ".join(missing))
    if shutil.which("xcrun"):
        check_compiler()
    if args.action in ("check-host", "check"):
        for problem in issues:
            print("Missing prerequisite:", problem)
        if "TrustCache" not in includes:
            print("A kernel built with fallback headers is limited to compile checks")
        if issues:
            return 2
        print("RX PASS Intel reference and build tools (target volume not checked)"
              if args.action == "check-host" else "RX PASS KDK and volume check")
        return 0
    check(not issues, "\n".join(issues))
    if args.action == "collection":
        check("TrustCache" in includes or args.kernel,
              "Use --headers for matching TrustCache or --kernel for your verified build")
    check(not args.kernel or args.action == "collection", "Use --kernel only with collection")
    dest = args.out.expanduser().resolve()
    check(dest != ROOT and ROOT not in dest.parents, "Output must be outside the repository")
    check(not any(c.isspace() for c in str(dest)+str(kit)), "Use paths without whitespace for XNU make")
    dest.mkdir(parents=True, mode=0o700, exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=dest, prefix="intel-tahoe-"))
    print("Private build directory", work, flush=True)
    if args.kernel:
        kernel = args.kernel.expanduser().resolve()
    else:
        env = os.environ.copy()
        env.pop("TRUSTCACHE_HEADERS", None)
        env.pop("XNU_EXTRA_HEADERS", None)
        env.pop("RX_DISKLESS_PROVIDER", None)
        env.pop("RX_X86_TREE", None)
        if hosted:
            check("TrustCache" in includes, "Hosted XNU requires the matching KDK headers")
            env["RX_X86_TREE"] = str(hosted.expanduser().resolve())
        env.update(KDKROOT=str(kit), OUT=str(work), XNU_SRC=str(work/"xnu"))
        extra = work/"extra-headers"
        if "TrustCache" in includes:
            env["TRUSTCACHE_HEADERS"] = str(includes["TrustCache"])
        for name in ("CodeSignature", "CoreEntitlements/V2"):
            if name in includes:
                shutil.copytree(includes[name], extra/name)
                if name == "CoreEntitlements/V2" and not (extra/name/"Kernel.h").is_file():
                    shutil.copyfile(kit/"System/Library/KernelSupport"/name/"Kernel.h", extra/name/"Kernel.h")
        if extra.exists():
            env["XNU_EXTRA_HEADERS"] = str(extra)
        subprocess.run(["/bin/bash", "mac/kernel.sh"], cwd=ROOT, env=env, check=True)
        kernel = work/("hosted" if hosted else "intel")/"kernel.development"
        if not kernel.is_file() and (work/"intel"/"kernel.compile-check").is_file():
            check(args.action == "build", "Unverified public TrustCache ABI. Collection stopped")
            print("RX COMPILE ONLY", work/"intel"/"kernel.compile-check")
            return 0
    development_kernel(kernel, hosted=bool(hosted))
    print("Linked Intel kernel", kernel, digest(kernel), flush=True)
    if args.action == "build":
        return 0
    output = work/"collections"
    output.mkdir()
    help_text = subprocess.check_output(["/usr/bin/kmutil", "create", "--help"],
                                        text=True, stderr=subprocess.STDOUT)
    cmd = command(kit, volume, kernel, output)
    for option in cmd:
        if option.startswith("--"):
            check(option in help_text, f"Unsupported kmutil create option {option}")
    subprocess.run(cmd, check=True)
    boot = output/"BootKernelExtensions.kc"
    system = output/"SystemKernelExtensions.kc"
    members = collection_ids(boot)
    for key in NEEDED:
        check(key in members, f"Required boot collection member missing: {key}")
    sys_members = collection_ids(system)
    check(sys_members, "System collection empty")
    summary = {"product": TARGET, "build": build, "darwin": DARWIN,
               "source_tag": TAG, "architecture": "x86_64",
               "boot_members": len(members), "system_members": len(sys_members),
               "required": list(NEEDED), "kernel_sha256": digest(kernel),
               "collections": {kc.name: digest(kc) for kc in (boot, system)}}
    (output/"manifest.json").write_text(json.dumps(summary, indent=2)+"\n", encoding="utf8")
    print(f"RX VERIFIED Intel filesets corecrypto AppleImage4 AMFI APFS boot={len(members)} system={len(sys_members)}")
    print("Local files only. No installation or change to boot configuration.")
    return 0


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=("check-host", "check", "build", "collection"), nargs="?", default="check")
    cli.add_argument("--kdk", type=Path, help="installed KDK_26.5_25F71.kdk folder")
    cli.add_argument("--headers", type=Path, help="matching external headers under a common parent")
    cli.add_argument("--hosted", type=Path, help="pinned xnulinux-intel/x86 source folder, for Linux-hosted XNU")
    cli.add_argument("--kernel", type=Path, help="existing verified Intel development kernel")
    cli.add_argument("--volume", type=Path, default=Path("/"), help="matching local Tahoe 26.5 root")
    cli.add_argument("--out", type=Path, default=Path.home()/"ryxunx-build")
    os.umask(0o077)
    try:
        return run(cli.parse_args())
    except (ValueError, OSError, struct.error, subprocess.CalledProcessError,
            plistlib.InvalidFileException) as error:
        print("KDK check or build stopped:", error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
