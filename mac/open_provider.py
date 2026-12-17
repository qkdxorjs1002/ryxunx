#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Stage XNULinux's Mbed TLS provider in a throwaway open XNU source tree.

This is the diskless development profile. It leaves XNU's boot PRNG, call
sites and registration checks intact and does not copy any Apple extensions.
"""
from pathlib import Path
import argparse
import os
import re
import shutil
import subprocess

PROJECT = Path(__file__).resolve().parents[1]
FAMILY = PROJECT / "upstream/kexts/free/corecrypto"
ADAPTER = PROJECT / "xnu/development"
REV = "82e69999f91126589a28b70dd75b69fbcabe2711"


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


def checkout(destination):
    if not destination.exists():
        subprocess.run(["git", "init", "-q", destination], check=True)
        subprocess.run(["git", "-C", destination, "fetch", "--depth=1",
                        "https://github.com/Mbed-TLS/mbedtls.git", REV], check=True)
        subprocess.run(["git", "-C", destination, "checkout", "-q", "--detach", REV], check=True)
    for cmd, expected in [(["rev-parse","HEAD"],REV),(["status","--porcelain"],"")]:
        value = subprocess.check_output(["git","-C",destination,*cmd],text=True).strip()
        check(value == expected, "Unexpected Mbed TLS tree")


def replace_section(src, start, end, replacement):
    check(src.count(start) == src.count(end) == 1, "Provider source changed")
    a, b = src.index(start), src.index(end)
    check(a < b, "Unexpected provider source layout")
    return src[:a] + replacement + src[b:]


def osfmk_services(unit, text):
    # These objects build as part of osfmk. Importing BSD's libkern.h
    # or the IOKit kext API here mixes the two clock_t and daddr_t ABIs.
    services = {
        "cc_kext.c": (("#include <libkern/libkern.h>", "#include <kern/misc_protos.h>"),),
        "cc_platform.c": (
            ("#include <IOKit/IOLib.h>", "#include <kern/kalloc.h>"),
            ("IOMallocZeroData(bytes)", "kalloc_data(bytes, Z_WAITOK | Z_ZERO)"),
            ("IOFreeData(b, bytes);", "kfree_data(b, bytes);"),
        ),
    }
    for old, new in services.get(unit, ()):
        check(text.count(old) == 1, f"Review XNULinux platform services in {unit}")
        text = text.replace(old, new)
    return text


def q35_platform(source):
    """Keep IOPanicPlatform as fallback and all normal matching checks."""
    for folder, target, unit in (
        ("osfmk/i386", "acpi.c", "q35_machine.inc"),
        ("iokit/Kernel", "IOPlatformExpert.cpp", "q35_iokit.inc"),
    ):
        parent = source/folder
        check((parent/target).is_file(), "Missing Q35 registration site")
        shutil.copyfile(ADAPTER/unit, parent/unit)
        shutil.copyfile(ADAPTER/"q35_madt.h", parent/"q35_madt.h")
        with (parent/target).open("a") as stream:
            stream.write(f'\n#include "{unit}"\n')
    catalogue = source/"iokit/KernelConfigTables.cpp"
    text = catalogue.read_text()
    before = '''    "   {"
    "     'IOClass'         = IOPanicPlatform;"'''
    driver = '''    "   {"
    "     'IOClass'         = RyxunxQ35Platform;"
    "     'IOProviderClass' = IOPlatformExpertDevice;"
    "     'IOProbeScore'    = 1000:32;"
    "   },"
'''
    check(text.count(before)==1 and "RyxunxQ35Platform" not in text,
          "Review XNU's IOKit catalogue")
    catalogue.write_text(text.replace(before, driver+before))


def configure(source, mbed):
    check(not any(os.environ.get(k) for k in ("KDKROOT","XNU_EXTRA_HEADERS","TRUSTCACHE_HEADERS")),
          "Do not mix the open diskless profile and KDK builds")
    check(source.name=="src" and source.parent.name.startswith("kernel.") and
          source.absolute()==source.resolve() and (source/"osfmk/conf/files.x86_64").is_file()
          and not (source/".git").exists(), "Need the disposable XNU build tree")
    pins = dict(line.split("=",1) for line in (FAMILY/"mbedtls.rev").read_text().splitlines()
                if line.startswith("MBEDTLS_"))
    check(pins["MBEDTLS_REV"]==REV and pins["MBEDTLS_VERSION"]=="3.6.8",
          "Review XNULinux's pinned Mbed TLS version")
    checkout(mbed)
    q35_platform(source)
    dest = source/"osfmk/ryxunx_cc"
    dest.mkdir()
    shutil.copytree(PROJECT/"upstream/xnu-patches/corecrypto/include", dest/"api")
    shutil.copytree(mbed/"include", dest/"include")
    shutil.copytree(FAMILY/"compat", dest/"compat")
    shutil.copyfile(mbed/"LICENSE", dest/"LICENSE.mbedtls")
    for h in (mbed/"library").glob("*.h"):
        shutil.copyfile(h, dest/h.name)
    config = (FAMILY/"mbedtls_config_xnulinux.h").read_text()
    config = "#define MBEDTLS_CTR_DRBG_C\n#define MBEDTLS_AES_ROM_TABLES\n" + config
    (dest/"mbedtls_config_xnulinux.h").write_text(config)
    header = replace_section((FAMILY/"cc_internal.h").read_text(),
        "#include <linux64/linux64.h>", "#endif\n\n/* every function",
        '#define xc_panic(...) panic(__VA_ARGS__)\n'
        'void rx_provider_random(void *, size_t);\n'
        '#define xc_random rx_provider_random\n')
    (dest/"cc_internal.h").write_text(header)
    shutil.copyfile(ADAPTER/"prng.inc", dest/"prng.inc")
    # XNU already has the seven direct KPI wrappers after the provider's
    # start and stop routines. Keep XNU's own single definitions.
    body = (FAMILY/"cc_kext.c").read_text()
    body = replace_section(body, "/* the kernel PRNG: the host's generator",
                           "static const struct cckprng_funcs kprng_funcs", '#include "prng.inc"\n\n')
    end = "/* Direct KPI entry points for kexts"
    check(body.count(end)==1, "Review duplicated KPI wrappers")
    body = body.split(end)[0].replace("random numbers from the host", "diskless VM CTR_DRBG")
    check(all(s in body for s in ("failed = xc_selftest();", "if (failed)",
                                  "register_crypto_functions(&functions)", "register_and_init_prng(")),
          "Provider registration must include the upstream self tests")
    files = pins["MBEDTLS_SOURCES"].split() + ["ctr_drbg.c"]
    check(all(re.fullmatch(r"[a-z0-9_]+\.c", f) for f in files), "Unsafe library source")
    units = {"rxmb_"+f:(mbed/"library"/f).read_text() for f in files}
    for unit in sorted(FAMILY.glob("cc_*.c")):
        name = "rx_"+unit.name
        text = body+(ADAPTER/"startup.inc").read_text() if unit.name=="cc_kext.c" else unit.read_text()
        units[name] = osfmk_services(unit.name, text)
    cfg = source/"osfmk/conf/files.x86_64"
    recipe = source/"osfmk/conf/Makefile.template"
    with cfg.open("a") as manifest, recipe.open("a") as rules:
        manifest.write("\n")
        rules.write("\n# Private to the open diskless build.\n")
        for name, code in units.items():
            # Include paths affect only these translation units. No changes
            # to XNU's built-in entropy sources or existing public headers.
            preamble = '#define MBEDTLS_CONFIG_FILE "mbedtls_config_xnulinux.h"\n'
            (dest/name).write_text(preamble+code)
            manifest.write(f"osfmk/ryxunx_cc/{name}\t\tstandard\n")
            base = "$(SRCROOT)/osfmk/ryxunx_cc"
            rules.write(f"{name[:-2]}.o_CFLAGS_ADD += -I{base}/api -I{base} -I{base}/include "
                        f"-idirafter {base}/compat\n")
    print("Staged diskless-only open provider", len(units), "C source files")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source",type=Path)
    cli.add_argument("mbed",type=Path)
    args = cli.parse_args()
    configure(args.source,args.mbed)
