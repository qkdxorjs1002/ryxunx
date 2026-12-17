#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Resolve the observed GPD device classes against the selected Linux kernel."""
from pathlib import Path
import argparse
import fnmatch
import hashlib
import json
import re
import shutil

PROFILE = Path(__file__).resolve().parents[1]/"profiles/g1628-04.json"
ADDITIONAL = ("iwlmvm", "btintel", "realtek", "hid_multitouch", "amd_pmc",
              "typec_ucsi", "ucsi_acpi", "xhci_hcd")
BUILTIN = ("ACPI_SLEEP", "PM_SLEEP", "PCI_MSI", "X86_AMD_PSTATE", "AMD_IOMMU",
           "I2C_DESIGNWARE_PLATFORM", "DRM_AMD_DC", "FW_LOADER")
# Include the entire AMD family because the GPU's IP discovery data is
# unavailable in a VM. Intel Bluetooth suffixes depend on controller ROM.
FIRMWARE = ("amdgpu/*.bin", "iwlwifi-ty-a0-gf-a0-*.ucode", "iwlwifi-ty-a0-gf-a0.pnvm",
            "intel/ibt-*.sfi", "intel/ibt-*.ddc", "rtl_nic/rtl8125*.fw")
REQUIRED = ("amdgpu/gc_11_5_0_pfp.bin", "amdgpu/gc_11_5_0_rlc.bin",
            "amdgpu/dcn_3_5_dmcub.bin", "amdgpu/vcn_4_0_5.bin",
            "iwlwifi-ty-a0-gf-a0.pnvm", "intel/ibt-0041-0041.sfi",
            "intel/ibt-0041-0041.ddc", "rtl_nic/rtl8125a-3.fw", "rtl_nic/rtl8125b-2.fw")


def require(test, message):
    if not test:
        raise ValueError(message)


def signature(value):
    require(re.fullmatch("[a-fA-F0-9]{6}",value), "Invalid device class")
    return value[:2].upper(),value[2:4].upper(),value[4:].upper()


def identifiers(value):
    require(re.fullmatch("[a-fA-F0-9]{4}:[a-fA-F0-9]{4}",value), "Invalid bus ID")
    return value.upper().split(":")


def queries(profile):
    # Unknown subsystem IDs and revisions are intentionally left unknown.
    # A revision-specific kernel ID alone cannot prove support.
    for key, driver in profile["pci"].items():
        vendor, device = identifiers(key)
        cc, sub, prog = signature(profile["pci_class"][key])
        alias = f"pci:v0000{vendor}d0000{device}sv????????sd????????bc{cc}sc{sub}i{prog}"
        yield key,alias,"xhci_pci" if driver=="xhci_hcd" else driver
    for key, driver in profile["usb"].items():
        vendor, device = identifiers(key)
        interfaces = profile["usb_interfaces"][key]
        require(interfaces, "Missing interface class")
        for cls in interfaces:
            cc, sub, prog = signature(cls)
            yield key,f"usb:v{vendor}p{device}d????dc??dsc??dp??ic{cc}isc{sub}ip{prog}in??",driver
    for key, driver in profile["acpi"].items():
        names = [key,*profile.get("acpi_compatible",{}).get(key,[])]
        require(all(re.fullmatch("[A-Z0-9]{7,8}",n) for n in names), "Invalid ACPI identifier")
        yield key,"acpi:"+":".join(names)+":",driver


def resolve(profile, aliases):
    by_driver = {}
    for line in aliases.splitlines():
        fields = line.split()
        if len(fields)==3 and fields[0]=="alias":
            by_driver.setdefault(fields[2].replace("-","_"),[]).append(fields[1])
    result = []
    for key, alias, driver in queries(profile):
        require(re.fullmatch("[a-z0-9_]+",driver), "Invalid driver name")
        require(any(fnmatch.fnmatchcase(alias,pattern) for pattern in by_driver.get(driver,())),
                f"No matching Linux alias for {key} and {driver}")
        result.append(driver)
    return result


def firmware(root, stage):
    src = (root/"usr/lib/firmware").resolve(strict=True)
    require(src.is_relative_to(root.resolve()), "Unexpected firmware source")
    files = sorted({path for pattern in FIRMWARE for path in src.glob(pattern)})
    for name in REQUIRED:
        require(src/name in files, f"Missing driver resource {name}")
    require(any(re.fullmatch(r"iwlwifi-ty-a0-gf-a0-\d+\.ucode",p.name) for p in files),
            "Missing AX210 microcode")
    verify = []
    for file in files:
        name = file.relative_to(src).as_posix()
        source = file.resolve(strict=True)
        require(re.fullmatch(r"[a-zA-Z0-9_./+-]+",name) and source.is_relative_to(src)
                and source.is_file() and 0 < source.stat().st_size <= (16<<20),
                "Unrecognized firmware file or link")
        dest = stage/"lib/firmware"/name
        dest.parent.mkdir(exist_ok=True,parents=True)
        with source.open("rb") as inp, dest.open("xb") as out:
            shutil.copyfileobj(inp,out)
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        verify.append(f"{digest}  /lib/firmware/{name}\n")
    with (stage/"driver-checksums").open("x") as out:
        out.writelines(verify)
    return len(files)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("root",type=Path)
    cli.add_argument("version")
    cli.add_argument("firmware",type=Path)
    cli.add_argument("stage",type=Path)
    args = cli.parse_args()
    require(re.fullmatch("[a-zA-Z0-9+_.-]+",args.version),"Invalid kernel version")
    require(args.stage.name.startswith("stage.") and args.stage.is_dir() and
            not args.stage.is_symlink() and (args.stage/"init").is_file(), "Expected a fresh VM initramfs")
    profile = json.loads(PROFILE.read_text())
    config = (args.root/"boot"/("config-"+args.version)).read_text().splitlines()
    for symbol in BUILTIN:
        require("CONFIG_"+symbol+"=y" in config, f"Kernel configuration lacks {symbol}")
    aliases = (args.root/"lib/modules"/args.version/"modules.alias").read_text()
    devices = resolve(profile, aliases)
    drivers = sorted(set(devices).union(ADDITIONAL))
    size = firmware(args.firmware,args.stage)
    with (args.stage/"driver-targets").open("x") as out:
        out.write("".join(d+"\n" for d in drivers))
    print(f"RX PASS GPD aliases={len(devices)} modules={len(drivers)} firmware={size} builtins={len(BUILTIN)}")


if __name__=="__main__":
    main()
