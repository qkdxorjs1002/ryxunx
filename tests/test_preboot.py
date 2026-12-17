# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import io
import os
import plistlib
import stat
from types import SimpleNamespace
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import uuid
import zipfile
import zlib

from tools import unseal
if sys.platform == "linux":
    import fcntl
    from boot import preboot, checkpoint, installer, status


class ArchiveTest(unittest.TestCase):
    @staticmethod
    def archive(entries):
        f = io.BytesIO()
        with zipfile.ZipFile(f, "w") as z:
            for name, val in entries.items():
                z.writestr(name, val)
        f.seek(0)
        return f

    def test_ciphertext_only(self):
        data = b"age-encryption.org/v1\n-> X25519 example\n"
        valid = {"ryxunx-xnu.age": data}
        self.assertEqual(unseal.encrypted(self.archive(valid)), data)
        for entries in [{"../ryxunx-xnu.age": data}, {**valid, "kernel": b""},
                        {"ryxunx-xnu.age": b"plaintext"}]:
            with self.assertRaises(ValueError):
                unseal.encrypted(self.archive(entries))

    def test_kernel_identity(self):
        sample = bytearray(struct.pack("<8I", 0xfeedfacf, 0x1000007, 3, 2, 1, 8, 0, 0) +
                           b"12345678Darwin Kernel Version 25.5.0/DEVELOPMENT_X86_64")
        digest = hashlib.sha256(sample).hexdigest()
        unseal.validate(sample, digest)
        with self.assertRaises(ValueError):
            unseal.validate(sample, "0"*64)
        for offset in (0, 4, 12, 16, 20):
            other = sample.copy()
            struct.pack_into("<I", other, offset, 0xffffffff)
            with self.assertRaises(ValueError):
                unseal.validate(other, hashlib.sha256(other).hexdigest())


@unittest.skipUnless(sys.platform == "linux", "Linux APFS file locking")
class TestGPT(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name).resolve()
        self.image = self.dir/"disk.raw"
        self.size = 8192
        self.table = bytearray(16384)
        self.table[:16] = preboot.APFS.bytes_le
        self.table[16:32] = uuid.uuid4().bytes_le
        struct.pack_into("<2Q", self.table, 32, 2048, 6143)
        self.rebuild()

    def test_checkpoint_compares_holes_and_used_extents(self):
        with tempfile.TemporaryFile() as a, tempfile.TemporaryFile() as b:
            for f in (a,b):
                f.truncate(1<<22)
                os.pwrite(f.fileno(),b"same",16384)
                os.pwrite(f.fileno(),b"end",(1<<22)-3)
            self.assertGreater(checkpoint.compare(a.fileno(),b.fileno()),0)
            os.pwrite(b.fileno(),b"new",2<<20)
            with self.assertRaises(ValueError):
                checkpoint.compare(a.fileno(),b.fileno())
            os.pwrite(a.fileno(),b"new",2<<20)
            os.pwrite(a.fileno(),b"bad",16384)
            with self.assertRaises(ValueError):
                checkpoint.compare(a.fileno(),b.fileno())
            b.truncate(0)
            with self.assertRaises(ValueError):
                checkpoint.compare(a.fileno(),b.fileno())

    def test_checkpoint_rejects_running_vm_before_copy(self):
        vm=self.dir/"tahoe-vm"
        vm.mkdir(mode=0o700)
        (vm/"target.raw").touch(mode=0o600)
        with (vm/"vmid").open("xb") as owner:
            fcntl.flock(owner,fcntl.LOCK_EX)
            with self.assertRaises(BlockingIOError):
                checkpoint.checkpoint(vm,self.dir/"pristine")
            self.assertFalse(list(vm.glob("checkpoint.*")))

    def test_save_fork_and_nested_trial(self):
        vm=self.dir/"tahoe-vm"
        vm.mkdir(mode=0o700)
        pristine=self.dir/"pristine"
        pristine.write_bytes(b"vars")
        vmid=uuid.uuid4().bytes_le
        for name, data in (("vmid",vmid),("vars.fd",b"test")):
            (vm/name).write_bytes(data)
            (vm/name).chmod(0o600)
        self.image.rename(vm/"target.raw")
        (vm/"target.raw").chmod(0o600)
        old=os.umask(0o077)
        self.addCleanup(os.umask,old)
        with patch.object(checkpoint.private_vm,"SIZE",self.size*512), \
                patch.object(checkpoint.shutil,"disk_usage",return_value=SimpleNamespace(free=8<<30)):
            first=checkpoint.checkpoint(vm,pristine)
            trial=checkpoint.checkpoint(vm,pristine,first.name)
            self.assertEqual((trial/"vmid").read_bytes(),vmid)
            self.assertEqual((trial/"vars.fd").read_bytes(),b"test")
            self.assertNotEqual((first/"target.raw").stat().st_ino,(trial/"target.raw").stat().st_ino)
            with (trial/"target.raw").open("r+b") as f:
                os.pwrite(f.fileno(),b"new",512*2500)
            nested=checkpoint.checkpoint(vm,pristine,trial=trial.parent.name)
            new=checkpoint.checkpoint(vm,pristine,nested.name,trial.parent.name)
            self.assertEqual(new.parent.parent,vm)
            for f,expected in ((vm,b"\0"*3),(first,b"\0"*3),(new,b"new")):
                with (f/"target.raw").open("rb") as s:
                    self.assertEqual(os.pread(s.fileno(),3,512*2500),expected)
            (trial/"complete").write_bytes(b"0"*len(checkpoint.MARKER))
            with self.assertRaises(ValueError):
                checkpoint.checkpoint(vm,pristine,trial=trial.parent.name)

    def test_launcher_lease(self):
        target = self.dir/"target.raw"
        self.image.rename(target)
        with (self.dir/"vmid").open("w+b") as held, tempfile.TemporaryFile() as wrong:
            fcntl.flock(held, fcntl.LOCK_EX)
            with self.assertRaises(ValueError), preboot.offline(target, wrong.fileno()):
                self.fail("unrelated lease accepted")
            with preboot.offline(target, held.fileno()) as fd:
                self.assertEqual(len(preboot.containers(fd)), 1)
            with self.assertRaises(BlockingIOError), preboot.offline(target):
                self.fail("launcher lock lost")

    def test_status_never_creates_media(self):
        vm=self.dir/"tahoe-vm"
        with self.assertRaises(ValueError):
            status.inspect(vm,self.dir/"pristine",self.dir)
        self.assertFalse(vm.exists())
        vm.mkdir(mode=0o700)
        for trial in (None,"..","trial.unfin1sh","trial.bad/path"):
            with self.subTest(trial=trial),self.assertRaises((ValueError,OSError)):
                status.inspect(vm,self.dir/"pristine",self.dir,trial)
        self.assertFalse(list(vm.iterdir()))

    def test_fork_rejects_path_and_incomplete_checkpoints(self):
        vm = self.dir/"tahoe-vm"
        vm.mkdir(mode=0o700)
        name = "checkpoint.abc_1234"
        for spec in ("../" + name, name + "/x", "checkpoint.x", "", "trial.abc_1234"):
            with self.subTest(spec=spec), self.assertRaises(ValueError):
                checkpoint.checkpoint(vm, self.dir/"pristine", spec)
        (vm/name).mkdir(mode=0o700)
        with self.assertRaises(FileNotFoundError):
            checkpoint.checkpoint(vm, self.dir/"pristine", name)
        with (vm/name/"complete").open("xb") as f:
            os.fchmod(f.fileno(), 0o600)
            f.write(b"0" * len(checkpoint.MARKER))
        with self.assertRaises(ValueError):
            checkpoint.checkpoint(vm, self.dir/"pristine", name)
        self.assertFalse(list(vm.glob("trial.*")))

    def test_installer_selection(self):
        key = str(uuid.uuid4()).upper()
        target, pre = {}, {}
        root = SimpleNamespace(number_of_sub_file_entries=1, sub_file_entries=[
            SimpleNamespace(name=key, file_mode=stat.S_IFDIR)])
        def entry(files, path):
            if path not in files:
                return None
            raw = plistlib.dumps(files[path])
            return SimpleNamespace(file_mode=stat.S_IFREG, size=len(raw), read=io.BytesIO(raw).read)
        disk = SimpleNamespace(name="ryxunx", identifier=key,
                               get_file_entry_by_path=lambda p: entry(target, p))
        boot = SimpleNamespace(name="Preboot", identifier=str(uuid.uuid4()), root_directory=root,
                               get_file_entry_by_path=lambda p: entry(pre, p))
        flags = {"Kernel Cache": installer.BOOT + installer.KC,
                 "Kernel Flags": installer.FLAGS, "Root UUID": key}
        version = {"ProductBuildVersion": "25G429", "ProductVersion": "26.7.4"}
        sysver = "/System/Library/CoreServices/SystemVersion.plist"
        pre["/" + key + sysver] = version
        for files, path in ((target, installer.BOOT), (pre, "/" + key + installer.MSU)):
            files[path + "/SystemVersion.plist"] = version.copy()
            files[path + "/com.apple.Boot.plist"] = flags.copy()
        volumes = [disk, boot]
        self.assertEqual(installer.select(volumes)[3], key)
        for files, path in ((target, installer.BOOT), (pre, "/" + key + installer.MSU)):
            for name, val in (("Root UUID", str(uuid.uuid4())),
                              ("Kernel Flags", installer.FLAGS + " extra=1"),
                              ("Kernel Cache", "/wrong.kc")):
                info = files[path + "/com.apple.Boot.plist"]
                info[name] = val
                with self.assertRaises(ValueError):
                    installer.select(volumes)
                info[name] = flags[name]
        target[sysver] = version
        with self.assertRaises(ValueError):
            installer.select(volumes)
        del target[sysver]
        with self.assertRaises(ValueError):
            installer.select(volumes + [boot])
        target[installer.BOOT + "/SystemVersion.plist"]["ProductBuildVersion"] = "25G400"
        with self.assertRaises(ValueError):
            installer.select(volumes)

    def test_restore_to_postinstall_to_normal(self):
        key=str(uuid.uuid4()).upper()
        prefix="/"+key
        plist="/System/Library/CoreServices/SystemVersion.plist"
        build={"ProductBuildVersion":"25G429","ProductVersion":"26.7.4"}
        flags=prefix+installer.MSU+"/com.apple.Boot.plist"
        pre={prefix+plist:build,prefix+installer.MSU+"/SystemVersion.plist":build,
             flags:{"Kernel Flags":installer.RESTORE, "Root UUID":key,
                    "Kernel Cache":installer.MSU+installer.KC}}
        def volume(name,identity,files):
            def entry(path):
                if path not in files:
                    return None
                raw=plistlib.dumps(files[path])
                return SimpleNamespace(file_mode=stat.S_IFREG,size=len(raw),read=io.BytesIO(raw).read)
            return SimpleNamespace(name=name,identifier=identity,get_file_entry_by_path=entry)
        boot=volume("Preboot",str(uuid.uuid4()),pre)
        boot.root_directory=SimpleNamespace(number_of_sub_file_entries=1,sub_file_entries=[
            SimpleNamespace(name=key,file_mode=stat.S_IFDIR)])
        system=volume("ryxunx",str(uuid.uuid4()),{plist:build})
        data=volume("ryxunx - Data",key,{})
        volumes=[boot,system,data]
        self.assertTrue(installer.pending(volumes))
        self.assertEqual(installer.select(volumes)[3],key)
        with self.assertRaises(ValueError):
            installer.select([boot,data])
        pre[flags]["Kernel Flags"]=installer.FLAGS
        with self.assertRaises(ValueError):
            installer.select(volumes)
        conf=prefix+"/Library/Preferences/SystemConfiguration/com.apple.Boot.plist"
        extra=prefix+"/System/Library/CoreServices/com.apple.Boot.plist"
        pre[conf]={"Kernel Flags":""}
        pre[extra]={"Kernel Cache":r"boot\System\Library\KernelCollections\BootKernelExtensions.kc",
                    "Kernel Flags":"-bsdmgroot"}
        hashfile=prefix+"/usr/standalone/OS.dmg.root_hash"
        pre[hashfile]=b"root"
        pre[hashfile+".x86legacyap.im4m"]=b"manifest"
        with self.assertRaisesRegex(ValueError,"pending"):
            installer.select_system(volumes)
        del pre[flags]
        self.assertFalse(installer.pending(volumes))
        self.assertEqual(installer.select_system(volumes)[2],key)
        with self.assertRaisesRegex(ValueError,"migration"):
            installer.select_system(volumes,normal_only=True)
        for change in ({"Kernel Flags":"-bsdmgroot extra=1"},{"Kernel Flags":""},[]):
            pre[extra]=change
            with self.assertRaises(ValueError):
                installer.select_system(volumes)
        del pre[extra]
        self.assertEqual(installer.select_system(volumes,normal_only=True)[2],key)
        for invalid in (volumes+[system],volumes+[data],[system,boot],[system,data]):
            with self.assertRaises(ValueError):
                installer.select_system(invalid)
        for keyname in (conf,hashfile,hashfile+".x86legacyap.im4m"):
            value=pre.pop(keyname)
            with self.assertRaises(ValueError):
                installer.select_system(volumes)
            pre[keyname]=value
        pre[conf]["Kernel Flags"]="-x"
        with self.assertRaises(ValueError):
            installer.select_system(volumes)

    def test_msu_asset_content(self):
        data = bytes(1 << 20) + b"end"
        asset = self.dir/"boot.kc"
        asset.write_bytes(data)
        def node(_):
            return SimpleNamespace(file_mode=stat.S_IFREG, size=len(data),
                                   read=io.BytesIO(data).read)
        v = SimpleNamespace(get_file_entry_by_path=node)
        installer.compare(v, "/boot.kc", asset)
        asset.write_bytes(data[:-1] + b"x")
        with self.assertRaises(ValueError):
            installer.compare(v, "/boot.kc", asset)

    def rebuild(self):
        with self.image.open("wb") as f:
            f.truncate(self.size * 512)
            for lba, array in ((1, 2), (self.size-1, self.size-33)):
                h = bytearray(512)
                h[:8] = b"EFI PART"
                struct.pack_into("<2I", h, 8, 65536, 92)
                struct.pack_into("<4Q", h, 24, lba, self.size-lba, 34, self.size-34)
                struct.pack_into("<Q3I", h, 72, array, 128, 128, zlib.crc32(self.table))
                struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
                f.seek(512*lba)
                f.write(h)
                f.seek(512*array)
                f.write(self.table)
            f.seek(512*2048+32)
            f.write(struct.pack("<4sIQ", b"NXSB", 4096, 512))

    def test_window(self):
        with preboot.offline(self.image) as fd:
            p, = preboot.containers(fd)
            self.assertEqual(p.seek(32), 32)
            self.assertEqual(p.read(4), b"NXSB")
            self.assertEqual(p.seek(-3, 2), p.length-3)
            self.assertEqual(len(p.read(100)), 3)
            for delta in (-p.length-1, 1):
                with self.assertRaises(ValueError):
                    p.seek(delta, 2)

    def test_bounds_and_crc(self):
        for offset in [512, 1024, 512*(self.size-33), 512*(self.size-1),
                       512*2048+32, 512*2048+41]:
            with self.subTest(offset=offset):
                self.rebuild()
                with self.image.open("r+b") as f:
                    f.seek(offset)
                    f.write(b"\xff")
                with preboot.offline(self.image) as fd, self.assertRaises(ValueError):
                    preboot.containers(fd)
        self.table[128:256] = self.table[:128]
        self.rebuild()
        with preboot.offline(self.image) as fd, self.assertRaises(ValueError):
            preboot.containers(fd)

    def test_live_target_and_links(self):
        link = self.dir/"link"
        link.symlink_to(self.image)
        with self.assertRaises(ValueError), preboot.offline(link):
            self.fail("symlink accepted")
        target = self.dir/"target.raw"
        self.image.rename(target)
        with (self.dir/"vmid").open("wb") as held:
            fcntl.flock(held, fcntl.LOCK_EX)
            with self.assertRaises(BlockingIOError), preboot.offline(target):
                self.fail("opened active VM")


if __name__ == "__main__":
    unittest.main()
