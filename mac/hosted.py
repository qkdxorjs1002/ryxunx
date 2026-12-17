#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Apply the reviewed Linux x86 machine layer to a disposable Apple tree."""
import argparse
import shutil
import subprocess
import os
from pathlib import Path
import hashlib
import re


def patch_inputs(base):
    if not base.is_dir():
        raise ValueError("missing pinned x86 checkout")
    shared = base/"include"/"xnulinux_x86_host.h"
    seq = [shared]
    for n in range(3,32):
        if n in (15,28,30):
            continue
        path, = (base/"xnu-build"/"patches").glob(f"{n:04}-*.patch")
        seq.append(path)
    return seq


def fingerprint(seq):
    h = hashlib.sha256()
    for p in seq:
        h.update(p.name.encode()+b"\0")
        h.update(hashlib.sha256(p.read_bytes()).digest())
    return h.hexdigest()


REV = "b2245ce0ce368e4dff0bb647c91011202e8a130a"
PATCHES = "e7c146d2c9f751b52923850279ca89e27028966a6ec8df4e07672bb3e8fb7778"


def replace_once(path, old, new):
    data = path.read_bytes()
    if data.count(old) != 1:
        raise ValueError("unexpected source context: "+path.name)
    path.write_bytes(data.replace(old, new))


def tahoe(path):
    """The upstream series also targets an ARM-derived macOS 27 tree.

    Apple's 26.5 tree has its native kalloc metadata, AMFI v4 and BSD
    startup. Keep those. Do not select the per-process VMM override,
    macOS 27 spawn/SSE emulation, or the downstream signature hash cache.
    """
    seq = int(path.name[:4])
    pieces = re.split(rb"(?m)(?=^diff --git )", path.read_bytes())
    for part in pieces:
        if not part:
            continue
        name = part.splitlines()[0].split()[2]
        if (seq, name) in ((6, b"a/bsd/kern/bsd_init.c"), (7, b"a/libkern/libkern/amfi/amfi.h"),
                           (23, b"a/osfmk/i386/pmap.h")):
            continue
        if seq == 6 and name == b"a/osfmk/kern/kalloc.c":
            hunks = re.split(rb"(?m)(?=^@@ )", part)
            if len(hunks) != 6 or b"-#ifdef BCM2837" not in hunks[2]:
                raise ValueError("unexpected kalloc patch")
            del hunks[2]
            part = b"".join(hunks)
        yield part


def lock_audit(src):
    """Optional diagnostics with no changes to lock or return semantics."""
    kern = src/"osfmk/kern"
    f = kern/"lock_rw.c"
    shutil.copyfile(Path(__file__).parents[1]/"xnu/lock_audit.inc", kern/"lock_audit.inc")
    mark = b"__attribute__((always_inline))\nvoid\nlck_rw_lock_count_inc"
    replace_once(f, mark, b'#include "lock_audit.inc"\n'+mark)
    inc = b"if (thread->rwlock_count++ == 0) {"
    dec = b"release_assert(thread->rwlock_count-- > 0);"
    replace_once(f, inc, b"rx_record_rw(thread, lock, true, (uintptr_t)__builtin_return_address(0));\n\t"+inc)
    replace_once(f, dec, b"rx_record_rw(thread, lock, false, 0);\n\t"+dec)
    mark = b'\t\tpanic("Returning to userspace with rw lock held,'
    replace_once(kern/"thread_act.c", mark,
                 b'\t\t{ extern void rx_explain_rw(thread_t); rx_explain_rw(thread); }\n'+mark)
    mark = b"\t\txnulinux_trace_unix(p, syscode, ta,"
    replace_once(src/"bsd/dev/i386/systemcalls.c", mark,
                 b'\t\textern void rx_audit_unix_return(thread_t, unsigned, int);\n'
                 b'\t\trx_audit_unix_return(thread, (unsigned)syscode, error);\n'+mark)


def policy_25g429(src):
    """Backport the paired VFS notifications used by the 25G429 policy.

    Match the x86 KDK's public debug types, preserving the legacy name
    for the first slot. The operation, authorization and success hook
    remain in vn_rename. The scope-end hook also runs when vn_rename
    fails, before the link and mount locks are dropped.
    """
    header = src/"security/mac_policy.h"
    old = b"mpo_vnode_notify_will_rename_swap_t"
    begin = b"mpo_vnode_notify_begin_rename_swap_t"
    end = b"mpo_vnode_notify_end_rename_swap_t"
    anchor = b"typedef void "+old+b"("
    data = header.read_bytes()
    original = data[data.index(anchor):].split(b");", 1)[0]+b");"
    replace_once(header, original,
                 original+b"\n\ntypedef "+old+b" "+begin+b";\ntypedef "+old+b" "+end+b";")
    replace_once(header, b"#define MAC_POLICY_OPS_VERSION 93 ", b"#define MAC_POLICY_OPS_VERSION 94 ")
    replace_once(header, b"mpo_reserved_hook_t                     *mpo_reserved16;",
                 end+b"      *mpo_vnode_notify_end_rename_swap;")
    entry = old+b"     *mpo_vnode_notify_will_rename_swap;"
    replace_once(header, entry, b"union {\n\t\t"+entry+b"\n\t\t"+begin+
                 b" *mpo_vnode_notify_begin_rename_swap;\n\t};")
    # Apple's diagnostic policy enumerates every slot, including reserved
    # ones. Keep the diagnostic consumer aligned with the public ABI.
    consumer = src/"bsd/kern/policy_check.c"
    replace_once(consumer, b"#if (MAC_POLICY_OPS_VERSION != 93)",
                 b"#if (MAC_POLICY_OPS_VERSION != 94)")
    replace_once(consumer, b".mpo_reserved16 = (mpo_reserved_hook_t *)common_hook,",
                 b"CHECK_SET_HOOK(vnode_notify_end_rename_swap)")
    replace_once(consumer, b"CHECK_SET_HOOK(vnode_notify_will_rename_swap)",
                 b"CHECK_SET_HOOK(vnode_notify_begin_rename_swap)")
    api = src/"security/mac_framework.h"
    decl = (b"void    mac_vnode_notify_will_rename_swap(vfs_context_t ctx,\n"
            b"    struct vnode *fvp, struct vnode *tvp);")
    replace_once(api, decl, decl.replace(b"_will_",b"_begin_")+b"\n"+decl.replace(b"_will_",b"_end_"))
    vfs = src/"security/mac_vfs.c"
    data = vfs.read_bytes()
    start = data.index(b"void\nmac_vnode_notify_will_rename_swap(")
    notify = data[start:data.index(b"\n}",start)+2]
    if notify.count(b"vnode_notify_will_rename_swap") != 2 or notify.count(b"(109, fvp)") != 2:
        raise ValueError("Unexpected MAC notification implementation")
    # Use the same MAC framework, credentials and labels on both sides.
    # Compile-time offsets stop a build with incompatible policy headers.
    checks = (
        b'_Static_assert(__builtin_offsetof(struct mac_policy_ops, mpo_vnode_notify_begin_rename_swap)'
        b' == 0x1d0, "25G429 begin slot");\n'
        b'_Static_assert(__builtin_offsetof(struct mac_policy_ops, mpo_vnode_notify_end_rename_swap)'
        b' == 0x1b8, "25G429 end slot");\n'
        b'_Static_assert(__builtin_offsetof(struct mac_policy_ops, mpo_vnode_notify_swap)'
        b' == 0x260, "25G429 notify slot");\n\n')
    replace_once(vfs, notify, checks+notify.replace(b"_will_",b"_begin_")+b"\n\n"+
                 notify.replace(b"_will_",b"_end_").replace(b"(109, fvp)",b"(110, fvp)"))
    syscalls = src/"bsd/vfs/vfs_syscalls.c"
    begin_call = b"mac_vnode_notify_will_rename_swap(ctx, fvp, tvp);"
    replace_once(syscalls, begin_call, begin_call.replace(b"_will_", b"_begin_"))
    anchor = b"\t    tdvp, &tvp, &tond->ni_cnd, tvap,\n\t    flags, ctx);\n"
    replace_once(syscalls, anchor, anchor+b"""
#if CONFIG_MACF
	if (ISSET(flags, VFS_RENAME_SWAP)) {
		mac_vnode_notify_end_rename_swap(ctx, fvp, tvp);
	}
#endif
""")
    print("RX ABI paired MAC rename-swap notifications for 25G429")


def resume_clock(src,header):
    """One ABI definition for Linux and XNU, applied after pin validation."""
    support=Path(__file__).resolve().parents[1]/"xnu"
    subprocess.run(["git","apply","--no-index",str(support/"resume-abi.patch")],
                   cwd=header,check=True)
    pm=src/"osfmk/i386/pmCPU.c"
    shutil.copyfile(support/"rx_clock.inc",pm.parent/"rx_clock.inc")
    replace_once(pm,b"\nvoid\nmachine_idle(void)\n",
                 b'\n#if XNULINUX_X86\n#include "rx_clock.inc"\n#endif\n\nvoid\nmachine_idle(void)\n')
    replace_once(pm,b"xnulinux_host->idle();",b"rx_host_idle(xnulinux_host);")


def prepare(src, base):
    seq = patch_inputs(base)
    if fingerprint(seq) != PATCHES:
        raise ValueError("x86 inputs must match xnulinux-intel "+REV)
    header = src/"EXTERNAL_HEADERS"/"xnulinux_x86"
    header.mkdir()
    shutil.copyfile(seq[0], header/seq[0].name)
    for patch in seq[1:]:
        data = b"".join(tahoe(patch))
        try:
            subprocess.run(["git", "apply", "--no-index", "--whitespace=nowarn", "-"],
                           cwd=src, input=data, check=True)
        except subprocess.CalledProcessError as e:
            raise ValueError("failed to apply "+patch.name) from e
    # A DMA32 allocation may end anywhere in the lower 4 GiB. Each
    # bootstrap PT covers 2 MiB. This kernel is built only for hosting.
    replace_once(src/"osfmk/i386/pmap.h", b"#define NKPT            500 ",
                 b"#define NKPT            2048 ")
    replace_once(src/"bsd/kern/bsd_init.c", b"#if DEBUG_BSDINIT\n",
                 b"#if DEBUG_BSDINIT || XNULINUX_X86\n")
    resume_clock(src,header)
    target = os.environ.get("RX_HOSTED_SYSTEM", "25G429")
    if target == "25G429":
        policy_25g429(src)
    elif target != "25F71":
        raise ValueError("Unknown system policy interface")
    if os.environ.get("RX_LOCK_AUDIT") == "1":
        lock_audit(src)
        print("RX ENABLED lock accounting for development")
    print("RX PATCHED hosted x86 Tahoe", REV, "machine patches", len(seq)-1)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("src", type=Path)
    parser.add_argument("base", type=Path)
    args = parser.parse_args()
    prepare(args.src.resolve(), args.base.resolve())
