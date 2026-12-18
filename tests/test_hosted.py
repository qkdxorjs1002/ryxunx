# SPDX-License-Identifier: GPL-2.0-only
"""Lab format, Apple target selection and single-boot evidence checks.
These fixtures are synthetic. No target executable, Apple asset or key is required.
"""
from pathlib import Path
from unittest.mock import patch
import contextlib
import hashlib
import io
import os
import re
import shutil
import struct
import tempfile
import unittest

from hosted import image
from mac import hosted_collection as kc
from mac import hosted_kexts
from tools.events import hosted_observations


def header(kind, n=0, length=0):
    return struct.pack("<8I",image.MAGIC,image.CPU,3,kind,n,length,0,0)


def collection():
    entries = []
    base = image.BASE
    names = sorted(image.REQUIRED)
    full = bytearray(4096*(len(names)+2))
    for i,name in enumerate(names):
        off = (i+1)*4096
        label = (name.encode()+b"\0")
        label += bytes(-len(label)%8)
        entries.append(struct.pack("<IIQQII",0x80000035,32+len(label),base+off,off,32,0)+label)
        full[off:off+32] = header(2 if name=="com.apple.kernel" else 11)
    pos = len(full)-4096
    raw = b"".join(entries)
    full[pos:pos+32+len(raw)] = header(12,len(entries),len(raw))+raw
    side = struct.pack("<8s6Q2I",b"XNU86KCS",base,len(full),base+pos,base+128,base+136,2,128,136)
    return full+side+struct.pack("<8s3Q",b"XNU86KC\0",len(full),len(side),0)


def bootlog():
    ts = "[   12.005002] "
    init = "com.apple.xpc.launchd|date <Notice>: "
    linux = [
        "RX VERIFIED isolated writable overlay",
        "RX BOOT tahoe-hosted AMD cpus=24",
        ts+"fki: x86_64 host, caps 0",
        ts+"xnu86: kernel collection: 54 MiB",
        ts+"xnu86: entering XNU cpu0 at address",
    ]
    xnu = [
        "Darwin Kernel Version 25.5.0: build/DEVELOPMENT_X86_64",
        "xnulinux: platform expert up",
        "xnulinux: XNU's own page tables loaded",
        "xnulinux: vstart done, on to i386_init",
        "Security policy loaded: Seatbelt sandbox policy (Sandbox)",
        "XnuPlatform: hosted by Linux",
        "bsd_init: calling init",
        "apfs_module_start:1: load: com.apple.filesystems.apfs",
        "root_hash_execution_cb:1: img4: successfully validated the payload and the manifest",
        "BSD root: disk2s4, major 1, minor 6",
        "apfs_vfsop_mount:3: disk2s4 Rooting from snapshot with xid 1.",
        "authenticate_root_hash:2: disk2s4 successfully validated on-disk root hash",
        "load_init_program: attempting to load /sbin/launchd",
        init+"hello, launchd",
        init+"System Integrity Protection is engaged.",
        init+"Early boot complete. Continuing system boot.",
        "ACMTRM: _startPolicy: startingInBaseSystem=NO startingInNormalOS=YES",
        "Waiting for DSMOS...",
    ]
    return "\n".join(linux+[ts+"xnu: "+l for l in xnu]+[
        "RX END hosted system observation","RX VERIFIED hosted trial metadata unchanged",""])


class Build(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("XNU_SRC"),"Apple OSS checkout required")
    def test_paired_vnode_callbacks_and_existing_access_checks(self):
        from mac.hosted import policy_25g429
        source = Path(os.environ["XNU_SRC"])
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            for rel in ("security/mac_policy.h","security/mac_framework.h","security/mac_vfs.c",
                        "bsd/kern/policy_check.c","bsd/vfs/vfs_syscalls.c"):
                (src/rel).parent.mkdir(parents=True,exist_ok=True)
                shutil.copyfile(source/rel,src/rel)
            policy_25g429(src)
            def entries(root):
                header = (root/"security/mac_policy.h").read_text()
                table = header.split("struct mac_policy_ops {",1)[1].split("\n};",1)[0]
                return re.findall(r"\*(mpo_\w+);",table)
            old, new = entries(source), entries(src)
            new.remove("mpo_vnode_notify_will_rename_swap")
            self.assertEqual(len(old),len(new))
            self.assertEqual([(i*8,a,b) for i,(a,b) in enumerate(zip(old,new)) if a!=b],[
                (0x1b8,"mpo_reserved16","mpo_vnode_notify_end_rename_swap"),
                (0x1d0,"mpo_vnode_notify_will_rename_swap","mpo_vnode_notify_begin_rename_swap")])
            calls = (src/"bsd/vfs/vfs_syscalls.c").read_text()
            before = calls.index("mac_vnode_notify_begin_rename_swap(")
            op = calls.index("error = vn_rename(",before)
            after = calls.index("mac_vnode_notify_end_rename_swap(",op)
            self.assertLess(after,calls.index("vnode_link_unlock(",op))
            self.assertNotIn("if (error",calls[op:after])
            check = (src/"bsd/kern/policy_check.c").read_text()
            self.assertIn("#if (MAC_POLICY_OPS_VERSION != 94)",check)
            for name in ("begin","end"):
                self.assertIn("CHECK_SET_HOOK(vnode_notify_"+name+"_rename_swap)",check)
            mac = (src/"security/mac_vfs.c").read_text()
            self.assertIn("mpo_vnode_check_rename(",mac)
            self.assertIn("mpo_vnode_notify_swap(",mac)
            self.assertIn("MAC_PERFORM(vnode_notify_end_rename_swap",mac)

    def test_keeps_system_services_and_separates_managed_inputs(self):
        cmd = kc.plan(Path("kcgen"),Path("kernel"),Path("/kit"),Path("/drivers"),Path("BootKC.kc"))
        cmd = [s.replace("\\","/") for s in cmd[1:]]
        self.assertIn("/drivers/XnuWiFi.kext",cmd)
        self.assertIn("/kit/System/Library/Extensions/Sandbox.kext",cmd)
        self.assertIn("/kit/System/Library/Extensions/Quarantine.kext",cmd)
        self.assertIn("/kit/System/Library/Extensions/Dont Steal Mac OS X.kext",cmd)
        self.assertEqual(len([s for s in cmd if s.endswith("AppleGPUWrangler.kext")]),1)
        self.assertNotIn("--detour",cmd)
        self.assertFalse(any("install" in arg for arg in cmd))

    def test_apple_package_chain(self):
        sig = ("Status: signed Apple Software\n  1. Software Update\n"
               "  2. Apple Software Update Certification Authority\n  3. Apple Root CA\n")
        kc.verify_package(sig)
        for bad in ("",sig.replace("signed","unsigned"),sig.replace("Update\n","Example\n"),
                    sig.replace("Root CA","Root CA Other"),sig+sig):
            with self.assertRaises(ValueError):
                kc.verify_package(bad)

    def test_wcl_layout(self):
        vt = "0000000000007000 S __ZTV7XnuWiFi\n"
        refs = ("00007c70 False UNSIGND __ZN17IO80211Controller14debugStateInitEv\n"
                "00007d98 False UNSIGND __ZN17IO80211Controller25allocIO80211RecursiveLockEv\n"
                "00007dc8 False UNSIGND __ZN17IO80211Controller13getPostOfficeEv\n")
        with patch.object(hosted_kexts.subprocess,"check_output",side_effect=[vt,refs]):
            hosted_kexts.check_wireless_abi(Path("driver"))
        with patch.object(hosted_kexts.subprocess,"check_output",side_effect=[vt,refs.replace("7d98","7da8")]):
            with self.assertRaises(ValueError):
                hosted_kexts.check_wireless_abi(Path("driver"))

    def test_no_success_for_missing_bluetooth_peer(self):
        data = ("\tif (!peer) {\n\t\tdone = size;\n\t} else {\n"
                "\t\tint tries = sleep ? 100 : 1;\n\t\txnulinux_chan_write(kBtChan, a, b);\n\t}\n"
                "\treturn kIOReturnSuccess;\n}\n\nIOReturn XnuBluetooth::dequeueData")
        out = hosted_kexts.bluetooth_source(data)
        self.assertNotIn("done = size;",out)
        self.assertIn("return kIOReturnNotReady",out)
        self.assertIn("kIOReturnNoSpace",out)

    def test_fileset_inventory_and_bad_pointers(self):
        self.assertEqual(image.fileset(collection()),image.REQUIRED)
        for at,value in ((-4,1),(-36,128),(-36,0x7fffffff),(4096+4,0x100000c),
                         (-4096-96+32+16,0),(-4096-96+32+24,4)):
            data = collection()
            struct.pack_into("<I",data,len(data)+at if at<0 else at,value)
            with self.subTest(at=at),self.assertRaises(ValueError):
                image.fileset(data)
        for fragment in (b"",collection()[:-1],collection()[1:],collection()+bytes(8)):
            with self.assertRaises(ValueError):
                image.fileset(fragment)

    def test_never_write_to_git(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            (root/".git").mkdir()
            with self.assertRaises(ValueError):
                kc.outside(root/"private")


class Session(unittest.TestCase):
    def test_smp_platform_and_policy_are_independent_but_both_required(self):
        lines = bootlog().split("\n")
        policy = next(n for n,l in enumerate(lines) if "Seatbelt sandbox policy" in l)
        platform = next(n for n,l in enumerate(lines) if "XnuPlatform: hosted" in l)
        lines[policy],lines[platform]=lines[platform],lines[policy]
        trial = "\n".join(lines)
        self.assertEqual(hosted_observations(trial,"tahoe-hosted")["chain"],"startup")
        for key,stage in (("Seatbelt sandbox policy","sandbox"),("XnuPlatform: hosted","iokit")):
            self.assertEqual(hosted_observations(trial.replace(key,"missing"),"tahoe-hosted")["failure"],stage)
        late=lines.pop(policy)
        lines.insert(lines.index(next(l for l in lines if "apfs_module_start" in l)),late)
        self.assertEqual(hosted_observations("\n".join(lines),"tahoe-hosted")["failure"],"bsd")

    def test_one_chain_only(self):
        full = bootlog()
        valid = hosted_observations(full,"tahoe-hosted")
        self.assertEqual(valid["chain"],"startup")
        self.assertTrue(valid["overlay"] and valid["normal"])
        self.assertFalse(valid["windowserver_spawn"])
        self.assertEqual(hosted_observations(full+full,"tahoe-hosted")["failure"],"session")
        self.assertEqual(hosted_observations(full,"tahoe-bridge")["failure"],"session")
        # Presence in a different boot, or in a cryptex, does not prove root trust.
        split = full.replace("2: disk2s4","2: os.dmgs1")
        self.assertEqual(hosted_observations(split,"tahoe-hosted")["failure"],"trusted")
        other = full.replace("xnu: com.apple.xpc.launchd|","com.apple.xpc.launchd|")
        self.assertEqual(hosted_observations(other,"tahoe-hosted")["failure"],"launchd")
        self.assertFalse(hosted_observations(full.replace("isolated writable","offline"),"tahoe-hosted")["overlay"])

    def test_milestones_do_not_pass_after_panic(self):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()) as out:
            path = Path(tmp)/"boot"
            path.write_text(bootlog())
            image.report("tahoe-hosted",path)
            self.assertIn("early boot only",out.getvalue())
            self.assertIn("PENDING",out.getvalue())
            crash = ("[   52.123] xnu: com.apple.xpc.launchd|date (system/com.apple.WindowServer [139]) "
                     "<Notice>: exited due to SIGABRT | sent by WindowServer[139]\n")
            failed = bootlog().replace("RX END hosted system observation",crash*2+"RX END hosted system observation")
            self.assertEqual(hosted_observations(failed,"tahoe-hosted")["windowserver_crashes"],2)
            self.assertEqual(hosted_observations(failed.replace("SIGABRT","SIGTERM"),
                                                 "tahoe-hosted")["windowserver_crashes"],0)
            for bad in (failed,bootlog()+"panic(cpu 0 caller ...)\n",bootlog().replace("root: disk2s4","root: disk1s4"),
                        bootlog().replace("is engaged.","is disabled."),bootlog().replace("on-disk", "missing"),
                        bootlog().replace("startingInNormalOS=YES","startingInNormalOS=NO")):
                path.write_text(bad)
                with self.assertRaises(ValueError):
                    image.report("tahoe-hosted",path)


@unittest.skipIf(os.name=="nt","VM file lease requires a POSIX owner")
class Trial(unittest.TestCase):
    def test_private_transfer_is_digest_bound_and_exclusive(self):
        from hosted import receive
        with tempfile.TemporaryDirectory() as tmp:
            lab = Path(tmp).resolve()
            data = collection()
            expect = hashlib.sha256(data).hexdigest()
            output = lab/"hosted"/expect/"BootKC.kc"
            for invalid in (data[:-1],data+b"x",b""):
                with self.assertRaisesRegex(ValueError,"digest"):
                    receive.receive(io.BytesIO(invalid),lab,expect)
                self.assertFalse(output.exists())
            with self.assertRaises(ValueError):
                receive.receive(io.BytesIO(data),lab,expect)
            self.assertFalse(output.exists())
            with patch.object(receive,"local_pointers",return_value=[]):
                self.assertEqual(receive.receive(io.BytesIO(data),lab,expect),(len(image.REQUIRED),0))
                with self.assertRaisesRegex(ValueError,"already present"):
                    receive.receive(io.BytesIO(data),lab,expect)
            self.assertEqual(output.read_bytes(),data)
            self.assertEqual(output.stat().st_mode&0o777,0o600)
            self.assertEqual(output.stat().st_nlink,1)

    def test_mirror_requires_a_nonblank_correctly_rotated_picture(self):
        from hosted.overlay import mirror_pixels
        src = bytearray(2560*1600*3)
        dst = bytearray(1920*1080*3)
        self.assertFalse(mirror_pixels(src,dst,True))
        for y in (8,24,48,56,152,368,488,840,856,1040):
            x = 200
            sx,sy = (2*(x-96)+1)*20//27,(2*y+1)*20//27
            dst[3*(1920*y+x)]=src[3*(sx*1600+1599-sy)]=255
        self.assertTrue(mirror_pixels(src,dst,True))
        self.assertFalse(mirror_pixels(src,dst,False))
        dst[0]=10
        self.assertFalse(mirror_pixels(src,dst,True))

    def test_only_measured_snapshot(self):
        from hosted.system import snapshot
        def der(tag,payload):
            length = len(payload)
            n = bytes([length]) if length<128 else bytes([129,length])
            return bytes([tag])+n+payload
        def root(digest):
            raw = struct.pack("<4I",2,0,1,32)+digest+bytes(160)
            return der(48,der(22,b"IM4P")+der(22,b"xsys")+der(22,b"0")+der(4,raw))
        expected = bytes(range(32))
        obj = root(expected)
        manifest = der(48,der(22,b"IM4M"))
        self.assertEqual(snapshot(obj,manifest),"com.apple.os.update-"+expected.hex().upper())
        for malformed in (root(bytes(32)),obj[:-1],obj.replace(b"xsys",b"xfoo"),
                          obj+b"\0",b"\x30\x80"+obj[3:]):
            with self.assertRaises(ValueError):
                snapshot(malformed,manifest)

    def test_overlay_has_one_private_base(self):
        from hosted.overlay import check_devices, SIZE
        disk = Path("/private/target.raw")
        base = {"format":"raw","filename":str(disk),"virtual-size":SIZE}
        top = {"format":"qcow2","filename":"temporary","virtual-size":SIZE,"backing-image":base}
        drive = {"ro":False,"drv":"qcow2","backing_file_depth":1,"image":top}
        row = {"inserted":drive,"device":"target"}
        check_devices([row],disk)
        for change in ({"ro":True},{"drv":"raw"},{"backing_file_depth":2},
                       {"image":dict(top,filename=str(disk))},{"image":dict(top,**{"backing-image":{}})}):
            with self.assertRaises(ValueError):
                check_devices([dict(row,inserted=dict(drive,**change))],disk)
        with self.assertRaises(ValueError):
            check_devices([row,row],disk)
