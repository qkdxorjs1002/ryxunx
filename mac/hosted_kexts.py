#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build x86 IOKit bundles with the actual compile recipes of a private XNU build.

Adapted from Dippy1234/xnulinux-intel x86/kexts/build.py. Never installs,
loads or stages anything on the build Mac. A recipe is build code. Trust
only your own newly built object directory, never someone else's JSON.
"""
import argparse
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
from pathlib import Path
import hashlib

EXTENSIONS = ("XnuPlatform", "XnuDisk", "XnuHID", "XnuDisplay", "XnuEthernet",
              "XnuBattery", "XnuBluetooth", "XnuDrm", "XnuCpuMetal")
WIRELESS = "XnuWiFi"
AIRPORT_REV = "83c423ec5e9791d4f0a5a42cc97e98133642230a"
NETWORK_REV = "bb910e2b458939f6b1f53c0fa6907f258b431ea4"  # Apple IONetworkingFamily-188


def install_network_headers(repo, dest):
    # Materialize only tracked, regular headers from Apple's open source
    # release. The SDK excerpts omit the pull-model methods needed by WCL.
    git = ["/usr/bin/git", "--no-replace-objects", "-C", str(repo)]
    verified = subprocess.check_output([*git, "rev-parse", "--verify", NETWORK_REV+"^{commit}"],
                                       text=True).strip()
    if verified != NETWORK_REV:
        raise ValueError("Missing IONetworkingFamily-188")
    dest.mkdir(parents=True)
    for row in subprocess.check_output([*git, "ls-tree", NETWORK_REV], text=True).splitlines():
        fields, name = row.split("\t", 1)
        if not re.fullmatch(r"IO[A-Za-z0-9_]+\.h", name):
            continue
        mode, kind, obj = fields.split()
        if (mode,kind) != ("100644","blob"):
            raise ValueError("Unexpected network header")
        (dest/name).write_bytes(subprocess.check_output([*git,"cat-file","blob",obj]))
    if b"configureOutputPullModel" not in (dest/"IONetworkInterface.h").read_bytes():
        raise ValueError("Missing output queue interface")


def wireless_inputs(root):
    """Read only pinned Wi-Fi source and headers. No vendor firmware."""
    for part, want in (
        ("include/Airport", "ac2af48caa762acdd58953222899bc19287885e08ebf1f31cdaec3954bc6e35a"),
        ("x86/kexts/XnuWiFi", "00be97f76999c2da1345b7bbf9ad211a50a5a88225cff47e0e65173921ef4ca7"),
    ):
        path = root/part
        h = hashlib.sha256()
        if path.resolve() != path:
            raise ValueError("Unexpected wireless input location")
        for item in sorted(path.rglob("*")):
            if item.is_symlink():
                raise ValueError("Unexpected wireless input link")
            if item.is_dir():
                continue
            if not item.is_file() or item.stat().st_size > 2 << 20:
                raise ValueError("Invalid wireless input")
            h.update(item.relative_to(root).as_posix().encode()+b"\0")
            h.update(hashlib.sha256(item.read_bytes()).digest())
        if h.hexdigest() != want:
            raise ValueError("Wireless headers must match itlwm "+AIRPORT_REV+" and pinned XnuWiFi")


def airport_headers(root, inc):
    # itlwm supplies two placeholder vtable names for a different SDK.
    # Apple's IONetworkingFamily-188 already declares those methods. A
    # second declaration in the subclass would append two virtual slots.
    install_network_headers(root/"network", inc/"IOKit/network")
    network = (inc/"IOKit/network/IONetworkController.h").read_text()
    shutil.copytree(root/"include/Airport", inc/"Airport")
    header = inc/"Airport/macOS26/IO80211ControllerV2.h"
    data = header.read_text()
    for slot, symbol in ((6, "20allocatePacketNoWaitEj"), (7, "18setHardwareAssistsEjj")):
        name = re.match(r"\d+(\w+?)(?:Ejj|Ej)$", symbol)[1]
        prefix = f"    virtual void _RESERVEDIONetworkController{slot}() "
        alias = prefix + f'__asm__("__ZN19IONetworkController{symbol}");\n'
        if (data.count(alias) != 1 or not re.search(r"virtual\s+\w+\s+"+name+r"\s*\(", network)
                or not re.search(r"OSMetaClassDeclareReservedUsed\(\s*IONetworkController,\s*"
                                 + str(slot) + r"\)", network)):
            raise ValueError("Header version does not match the IONetworkController slots")
        data = data.replace(alias, "")
    header.write_text(data)


def check_wireless_abi(exe):
    # Cross-check three WCL declarations against the actual C++ vtable.
    # Its address point follows the offset-to-top and RTTI words.
    symbols = subprocess.check_output(["xcrun", "nm", "-n", exe], text=True)
    reloc = subprocess.check_output(["xcrun", "otool", "-rV", exe], text=True)
    vt = re.search(r"^([a-fA-F0-9]+) [Ss] __ZTV7XnuWiFi$", symbols, re.M)
    if not vt:
        raise ValueError("Missing XnuWiFi vtable")
    address = int(vt[1], 16)+16
    for offset, name in ((0xc60, "14debugStateInitEv"), (0xd88, "25allocIO80211RecursiveLockEv"),
                         (0xdb8, "13getPostOfficeEv")):
        slot = re.search(r"^([0-9a-fA-F]+) .*__ZN17IO80211Controller"+name+r"$", reloc, re.M)
        if not slot or int(slot[1], 16) != address+offset:
            raise ValueError("Unexpected WCL vtable slot for "+name)


def fingerprint(repo):
    paths = [repo/"x86/kcgen/kcgen.py", repo/"gpu/xnu-drm/xnudrm_proto.h"]
    for name in EXTENSIONS:
        paths.extend((repo/"x86/kexts"/name).glob("*"))
    h = hashlib.sha256()
    for f in sorted(paths):
        if not f.is_file() or repo not in f.resolve().parents:
            raise ValueError("Unexpected kext source tree")
        h.update(f.relative_to(repo).as_posix().encode()+b"\0")
        h.update(hashlib.sha256(f.read_bytes()).digest())
    return h.hexdigest()


EXPECTED = "2d5a671c419c66789fef275560dfac1c879feaef8d94e4c456cc66a1f705b775"


def platform_source(data):
    # The reference port can insert files into the Data volume from its
    # boot arguments. Omit the loader and its worker entirely for ryxunx.
    data, suffix = data.split("\n/*\n * The loader's files for macOS's Data volume")
    if "xnu_files_start(" not in suffix or "KMOD_EXPLICIT_DECL(" not in data:
        raise ValueError("Unexpected XnuPlatform source layout")
    for s in ('#include "files.h"', 'static void xnu_import_files(void);', '\txnu_import_files();'):
        if data.count(s) != 1:
            raise ValueError("Unknown file importer")
        data = data.replace(s+"\n", "")
    return data


def battery_source(data):
    # Publish measurements from the host only. The reference driver's
    # default "100%, AC, 15V" before its first packet is not a sample.
    prefix, rest = data.split("\tif (!pollChannel()) {")
    init, tail = rest.split("\tif (IOPMrootDomain *root", 1)
    if "applyState(def);" not in init or "def.pct = 100;" not in init:
        raise ValueError("Unknown battery initialization")
    data = prefix + "\tpollChannel();\n\n\tif (IOPMrootDomain *root" + tail
    edits = (
        ("bool fLoggedUp = false;", "uint32_t fLastFlags = ~0u;"),
        ("if (!fLoggedUp) {\n\t\tfLoggedUp = true;",
         "if (st.flags != fLastFlags) {\n\t\tfLastFlags = st.flags;"),
        ("if (cand.magic == XBAT_MAGIC) {",
         "if (cand.magic == XBAT_MAGIC && cand.pct <= 100 &&\n"
         "\t\t\t    cand.max_mah && cand.current_mah <= cand.max_mah &&\n"
         "\t\t\t    (cand.flags & XBAT_BATT_PRESENT) && !(cand.flags & ~15u) &&\n"
         "\t\t\t    (!(cand.flags & XBAT_CHARGING) || ((cand.flags & XBAT_AC_ONLINE) &&\n"
         "\t\t\t    !(cand.flags & XBAT_FULLY_CHARGED)))) {"),
    )
    for old, new in edits:
        if data.count(old) != 1:
            raise ValueError("Unknown battery protocol")
        data = data.replace(old, new)
    return data


def bluetooth_source(data):
    # An absent HCI controller must not consume a command or report success.
    # The first accepted transmit has a real FKI peer, never an emulator in
    # the serial driver. Report backpressure to IOSerialStreamSync.
    before, branch = data.split("\tif (!peer) {")
    missing, rest = branch.split("\t} else {\n\t\tint tries = sleep ? 100 : 1;", 1)
    if "done = size;" not in missing or "xnulinux_chan_write(kBtChan" not in rest:
        raise ValueError("Unexpected HCI transport")
    result = (before+"\tif (!peer)\n\t\treturn kIOReturnNotReady;\n\t{\n"+
              "\t\tint tries = sleep ? 100 : 1;"+rest)
    final = "\treturn kIOReturnSuccess;\n}\n\nIOReturn XnuBluetooth::dequeueData"
    if result.count(final) != 1:
        raise ValueError("Unknown HCI completion")
    return result.replace(final, final.replace("return kIOReturnSuccess;",
                          "return done ? kIOReturnSuccess : kIOReturnNoSpace;"))


def drm_source(data):
    include = '#include "../../../gpu/xnu-drm/xnudrm_proto.h"'
    anchor = 'setProperty("IOUserClientClass", "AGXDeviceUserClient");'
    if data.count(include)!=1 or data.count(anchor)!=1:
        raise ValueError("Unexpected DRM transport")
    data = data.replace(include, '#include "ryxunx_venus.h"')
    return data.replace(anchor, r'''static_assert(sizeof(xnudrm_hdr)==40 && sizeof(rx_venus_message)==224,
		"Intel Venus transport");
	rx_venus_status report;
	IOLockLock(gCallLock);
	int result = rx_venus_probe(linux64_hostcall, &report);
	IOLockUnlock(gCallLock);
	if (result || !rx_venus_valid(&report)) {
		IOLog("XnuDrm: Venus negotiation failed error=%d calls=%u\n", result, report.calls);
		IOService::stop(provider);
		return false;
	}
	setProperty("RyxunxVirtGPUFeatures", report.features, 32);
	setProperty("RyxunxCapsets", report.capsets, 32);
	setProperty("RyxunxVenusWire", report.wire, 32);
	setProperty("RyxunxVenusProtocol", report.protocol, 32);
	setProperty("RyxunxVulkanXML", report.xml, 32);
	IOLog("XnuDrm: Venus capabilities verified calls=%u context=%u\n",
	      report.calls, report.context);
	publishResource("RyxunxVenus");
	'''+anchor)


def compilation(recipe, root, source, obj, sdk):
    data = json.JSONDecoder().raw_decode(recipe.read_text().lstrip())[0]
    cwd = Path(data["directory"]).resolve()
    if root not in cwd.parents or not cwd.is_dir():
        raise ValueError("Unexpected build directory")
    args = data["arguments"]
    if args.count(data["file"]) != 1 or args.count("-o") != 1 or "XNULINUX_X86=1" not in args:
        raise ValueError("Use an x86 hosted kernel compile recipe")
    if args[args.index("-arch")+1] != "x86_64":
        raise ValueError("Unexpected architecture")
    call = ["/usr/bin/xcrun", "--sdk", "macosx", "clang++" if source.suffix == ".cpp" else "clang"]
    if source.name == "XnuWiFi.cpp":
        call += ["-I", str(obj.parent.parent/"wireless")]
    i = 1
    while i < len(args):
        opt = args[i]
        if opt == data["file"]:
            call.append(str(source))
        elif opt == "-o":
            call.extend(["-o", str(obj)])
            i += 1
        elif opt in ("-MT", "-MF", "-MJ", "-MQ", "-serialize-diagnostics"):
            i += 1
        elif opt not in ("-MD", "-MMD", "-Werror"):
            call.append(opt)
        i += 1
    call += ["-idirafter", str(sdk/"System/Library/Frameworks/Kernel.framework/Headers"),
             "-idirafter", str(obj.parent.parent/"include"), "-fno-color-diagnostics"]
    subprocess.run(call, cwd=cwd, check=True)


def entry_source(identifier, version, native):
    if (not re.fullmatch(r"[A-Za-z0-9_.-]+", identifier) or
            not re.fullmatch(r"[A-Za-z0-9.]+", version)):
        raise ValueError("Malformed bundle metadata")
    args = "kmod_info_t *module, void *data"
    names = [("native_" if native else "")+"kext_"+n for n in ("start", "stop")]
    result = "#include <mach/kmod.h>\n"
    for name in names:
        result += ("extern" if native else "static")+f" kern_return_t {name}({args})"
        result += ";\n" if native else " { (void)module; (void)data; return KERN_SUCCESS; }\n"
    return result + ('__attribute__((visibility("default"))) KMOD_EXPLICIT_DECL('
                     f'{identifier}, "{version}", {names[0]}, {names[1]})\n')


def build(name, tree, dest, obj, sdk):
    directory = tree/"x86/kexts"/name
    info = plistlib.loads((directory/"Info.plist").read_bytes())
    if info["CFBundleExecutable"] != name:
        raise ValueError("Unexpected binary name")
    recipes = {".cpp": obj/"iokit/DEVELOPMENT/IOPlatformExpert.cpo.json",
               ".c": obj/"osfmk/DEVELOPMENT/kalloc.o.json"}
    builddir = dest/"work"/name
    builddir.mkdir(parents=True)
    objects = []
    texts = []
    # Use this process's stderr for diagnostics, never print compile lines
    # or environment variables that might include private paths.
    def compile_source(src):
        out = builddir/(src.name+".o")
        compilation(recipes[src.suffix], obj, src, out, sdk)
        objects.append(out)
        texts.append(src.read_text())

    for src in sorted(directory.iterdir()):
        if src.suffix not in recipes:
            continue
        if name == "XnuPlatform":
            if src.name == "files.cpp":
                continue
            out = builddir/src.name
            out.write_text(platform_source(src.read_text()))
            src = out
        elif name == "XnuBattery" and src.name == "XnuBattery.cpp":
            out = builddir/src.name
            shutil.copyfile(directory/"battery_proto.h", builddir/"battery_proto.h")
            out.write_text(battery_source(src.read_text()))
            src = out
        elif name == "XnuHID" and src.name == "XnuHID.cpp":
            support = Path(__file__).resolve().parents[1]/"hosted"
            out = builddir/src.name
            shutil.copyfile(src, out)
            shutil.copyfile(support/"digitizer.h", builddir/"digitizer.h")
            subprocess.run(["/usr/bin/git", "apply", "--no-index",
                            str(support/"digitizer.patch")], cwd=builddir, check=True)
            src = out
        elif name == "XnuBluetooth" and src.name == "XnuBluetooth.cpp":
            out = builddir/src.name
            for local in directory.glob("*.h"):
                shutil.copyfile(local, builddir/local.name)
            out.write_text(bluetooth_source(src.read_text()))
            src = out
        elif name == "XnuDrm" and src.name == "XnuDrm.cpp":
            root = Path(__file__).resolve().parents[1]
            for local in (root/"xnu/ryxunx_venus.h", root/"linux/rx_venus.h",
                          tree/"gpu/xnu-drm/xnudrm_proto.h"):
                shutil.copyfile(local, builddir/local.name)
            out = builddir/src.name
            out.write_text(drm_source(src.read_text()))
            src = out
        compile_source(src)
    codes = "\n".join(texts)
    if "KMOD_EXPLICIT_DECL" not in codes:
        src = builddir/"entry.c"
        src.write_text(entry_source(info["CFBundleIdentifier"], info["CFBundleVersion"],
                                    "native_kext_start" in codes))
        compile_source(src)
    exe = builddir/name
    subprocess.run(["/usr/bin/xcrun", "ld", "-arch", "x86_64", "-kext", "-platform_version",
                    "macos", "26.5", "26.5", "-o", exe, *objects], check=True)
    subprocess.run(["/usr/bin/xcrun", "lipo", exe, "-verify_arch", "x86_64"], check=True)
    if name == WIRELESS:
        check_wireless_abi(exe)
    names = subprocess.check_output(["/usr/bin/xcrun", "nm", "-j", exe], text=True).splitlines()
    if "_kmod_info" not in names or any("xnu_import_files" in n or "xnu_files_start" in n for n in names):
        raise ValueError("Invalid extension entry points")
    bundle = dest/(name+".kext")/"Contents"
    (bundle/"MacOS").mkdir(parents=True)
    if name == "XnuCpuMetal":
        for match in info["IOKitPersonalities"].values():
            if "IOResourceMatch" in match:
                raise ValueError("Unknown GPU prerequisites")
            match["IOResourceMatch"] = "RyxunxVenus"
        (bundle/"Info.plist").write_bytes(plistlib.dumps(info))
    else:
        shutil.copyfile(directory/"Info.plist", bundle/"Info.plist")
    shutil.copyfile(exe, bundle/"MacOS"/name)
    print("RX EXTENSION x86_64", name, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument("object_dir", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--hid", type=Path, help="pinned Apple IOHIDFamily checkout from drivers.sh")
    parser.add_argument("--wifi", type=Path, help="pinned public itlwm include/Airport and x86/kexts/XnuWiFi")
    parser.add_argument("--drivers", nargs="+", choices=EXTENSIONS+(WIRELESS,), default=EXTENSIONS)
    args = parser.parse_args()
    if sys.platform != "darwin" or os.geteuid() == 0 or os.environ.get("GITHUB_ACTIONS") == "true":
        parser.error("Local Mac user only")
    tree, obj = args.tree.resolve(), args.object_dir.resolve()
    if fingerprint(tree) != EXPECTED:
        parser.error("Unverified x86 driver inputs")
    sdk = Path(os.environ["RX_SDKROOT"]).resolve()
    if not (sdk/"System/Library/Frameworks/Kernel.framework/Headers/IOKit/IOService.h").is_file():
        parser.error("Kernel.framework is required")
    os.umask(0o077)
    dest = args.out.resolve()
    if Path(__file__).resolve().parents[1] in (dest, *dest.parents):
        parser.error("Choose a fresh path outside this repository")
    dest.mkdir()
    # IOHIDDescriptorParser conditionally imports user-space MacTypes
    # when the entire SDK's usr/include appears in the compiler search.
    # Expose only the real kernel target header and the missing HID family.
    inc = dest/"work/include"
    (inc/"IOKit").mkdir(parents=True)
    (inc/"TargetConditionals.h").symlink_to(sdk/"usr/include/TargetConditionals.h")
    if WIRELESS in args.drivers:
        if not args.wifi:
            parser.error("XnuWiFi requires --wifi")
        wifi = args.wifi.resolve()
        wireless_inputs(wifi)
        airport_headers(wifi, dest/"work/wireless")
    if "XnuHID" in args.drivers:
        if not args.hid:
            parser.error("XnuHID requires --hid")
        hid = args.hid.resolve()
        rev = subprocess.check_output(["git", "-C", hid, "rev-parse", "HEAD"], text=True).strip()
        if rev != "e31e90a24c27ad6cbe981650d12a1a4124065b03" or not (hid/"IOHIDFamily/IOHIDPrivateKeys.h").is_file():
            parser.error("Unexpected IOHIDFamily source")
        (inc/"IOKit/hid").symlink_to(hid/"IOHIDFamily", target_is_directory=True)
    failed = []
    for name in args.drivers:
        try:
            build(name, wifi if name == WIRELESS else tree, dest, obj, sdk)
        except (ValueError, OSError, subprocess.CalledProcessError) as exc:
            failed.append(name)
            print("RX BLOCKED", name, type(exc).__name__, file=sys.stderr, flush=True)
    return int(bool(failed))


if __name__ == "__main__":
    sys.exit(main())
