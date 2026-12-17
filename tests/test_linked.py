# SPDX-License-Identifier: APSL-2.0
"""Exercise image selection and permissions using inert Mach-O metadata."""
from pathlib import Path
import hashlib
import struct
import tempfile
import unittest

from boot import fileset as m
from boot.observe import fault_site, symbols
from tools import linked

P = m.PAGE
HIB = m.VM+0x100000
TEXT = m.VM+0x200000
CONST = TEXT+3*P


def kernel(**extras):
    data = bytearray(7*P)
    commands = []

    def segment(name, addr, pages, at, perms, sections=()):
        s = m.Segment(name, addr, pages*P, at*P, pages*P, perms, perms)
        items = []
        for key, src, size in sections:
            attr = 0x80000400 if key == b"__text" else 0
            items.append(m.SECTION.pack(key, name, addr+src, size, at*P+src, 0, 0, 0, attr, 0, 0, 0))
        commands.append(s.command(b"".join(items)))

    segment(b"__TEXT",TEXT,2,0,5,[(b"__text",P,512)])
    segment(b"__HIB",HIB,2,2,3,[(b"__text",0,128),(b"__data",P,128)])
    segment(b"__DATA",TEXT+2*P,1,4,3)
    segment(b"__DATA_CONST",CONST,1,5,1,[(b"__kalloc_type",512,64),(b"__kalloc_var",576,64)])
    segment(b"__PRELINK_TEXT",TEXT+4*P,0,6,5)
    segment(b"__PRELINK_INFO",TEXT+4*P,0,6,3)
    segment(b"__LINKEDIT",TEXT+4*P,1,6,1)
    signature = b"Darwin Kernel Version 25.5.0: lab DEVELOPMENT_X86_64"
    data[P+1024:P+1024+len(signature)] = signature
    struct.pack_into("<I",data,P+2048,25)
    names = {n:TEXT+P+8*i for i,n in enumerate(linked.FUNCTIONS)}
    names.update({n:CONST+8*i for i,n in enumerate(linked.LATE)})
    names["version_major"] = TEXT+P+2048
    names.update(extras)
    strings = bytearray(b"\0")
    for i,(key, addr) in enumerate(names.items()):
        struct.pack_into("<IBBHQ",data,6*P+i*16,len(strings),15,1,0,addr)
        strings += b"_"+key.encode("ascii")+b"\0"
    data[6*P+1024:6*P+1024+len(strings)] = strings
    commands.append(struct.pack("<6I",m.LC_SYMTAB,24,6*P,len(names),6*P+1024,len(strings)))
    commands.append(struct.pack("<II",m.LC_DYSYMTAB,80)+bytes(72))
    commands.append(struct.pack("<II",m.LC_UUID,24)+bytes(16))
    commands.append(struct.pack("<6I",m.LC_VERSION,24,1,0,0,0))
    thread = bytearray(184)
    struct.pack_into("<4I",thread,0,m.LC_THREAD,len(thread),4,42)
    struct.pack_into("<Q",thread,144,HIB)
    commands.append(thread)
    body = b"".join(commands)
    assert len(body)+32 < P
    data[:32] = m.HEADER.pack(m.MH_64,m.X86_64,3,m.EXEC,len(commands),len(body),1,0)
    data[32:32+len(body)] = body
    return data


def digest(data):
    return hashlib.sha256(data).hexdigest()


def local_kernel(**more):
    entries = {name[1:]:TEXT+P+112+8*i for i,name in enumerate(
        linked.MACHINE+linked.SERVICES+linked.BATTERY+linked.MEMORY)}
    entries.update(rx_fki_console_write=TEXT+P+400, rx_fki_bind_cpu=TEXT+P+408,
                   rx_fki_cpu_geometry=TEXT+P+1536, cpu_number=TEXT+P+416,
                   scdatas=TEXT+2*P+128, cpu_data_ptr=TEXT+2*P+3584)
    data = kernel(**entries,**more)
    struct.pack_into("<4I",data,P+1536,1,128,24,0)
    for off in (128,3584):
        struct.pack_into("<Q",data,4*P+off,entries["scdatas"])
    return data


class DevelopmentBoot(unittest.TestCase):
    def setUp(self):
        private = tempfile.TemporaryDirectory()
        self.addCleanup(private.cleanup)
        self.path = Path(private.name)/"kernel.compile-check"
        self.image = kernel()
        self.path.write_bytes(self.image)

    def test_known_page_fault_is_bounded_by_the_next_symbol(self):
        table = {"_vm_map_store_crypto_init":TEXT, "_next":TEXT+24}
        def panic(addr):
            return f"panic(cpu 0 caller {TEXT:#x}): Kernel trap at {addr:#x}, type = 14=page fault, registers:"
        self.assertEqual(fault_site(panic(TEXT+14),table),"vm_map_store_crypto_init")
        for addr in (TEXT-1,TEXT+24,TEXT+0x10000):
            self.assertIsNone(fault_site(panic(addr),table))
        self.assertIsNone(fault_site(panic(TEXT),{}))
        self.assertIsNone(fault_site(panic(TEXT),{"_vm_map_store_crypto_init":TEXT}))
        self.assertIsNone(fault_site(panic(TEXT).replace("14=","13="),table))

    def test_single_member_preserves_code_and_addresses(self):
        result = m.pack(self.image,digest(self.image))
        self.assertEqual(result[2*P:8*P],self.image[P:])
        self.assertEqual(result,m.pack(self.image,digest(self.image)))
        syms = dict(symbols(self.path))
        self.path.write_bytes(result)
        self.assertEqual(syms,dict(symbols(self.path)))
        records = [m.SEG.unpack_from(result,p) for cmd,p,_ in m.commands(result,0,m.FILESET)
                   if cmd == m.LC_SEGMENT]
        segments = {r[2].rstrip(b"\0"):r for r in records}
        self.assertEqual(segments[b"__HIB"][8],5)
        self.assertEqual(segments[b"__HIB_DATA"][8],3)
        self.assertGreaterEqual(segments[b"__TEXT"][3],TEXT+5*P)
        with self.assertRaises(ValueError):
            linked.header(self.path,digest(result))

    def test_early_kernel_measurement(self):
        text = linked.header(self.path,digest(self.image))
        self.assertIn(f"RX_XNU_HIB_END {HIB+P:#x}ULL",text)
        self.assertIn(f"RX_XNU_LATE {CONST:#x}ULL",text)
        self.assertIn(f"RX_XNU_CODE {TEXT+P:#x}ULL",text)
        low,stage,_,_,_ = linked.layout(self.image)
        self.assertEqual(low,HIB)
        self.assertEqual(stage[:2*P],self.image[2*P:4*P])
        self.assertEqual(stage[2*P:TEXT-HIB],bytes(TEXT-HIB-2*P))
        with self.assertRaises(ValueError):
            linked.header(self.path,"0"*64)

    def test_machine_requires_both_distinct_text_symbols(self):
        cpu = TEXT+P+256
        clock = TEXT+P+320
        self.assertIn("RX_HAS_MACHINE 0", linked.header(self.path,digest(self.image)))
        good = kernel(rx_fki_cpu_init=cpu,rx_fki_clock_init=clock)
        self.path.write_bytes(good)
        hdr = linked.header(self.path,digest(good))
        self.assertIn("RX_HAS_MACHINE 1",hdr)
        self.assertIn(f"RX_XNU_rx_fki_clock_init {clock:#x}ULL",hdr)
        for invalid in (kernel(rx_fki_cpu_init=cpu), kernel(rx_fki_clock_init=clock),
                        kernel(rx_fki_cpu_init=cpu,rx_fki_clock_init=cpu),
                        kernel(rx_fki_cpu_init=CONST,rx_fki_clock_init=clock),
                        kernel(rx_fki_cpu_init=TEXT+P,rx_fki_clock_init=clock)):
            self.path.write_bytes(invalid)
            with self.assertRaisesRegex(ValueError,"machine entry"):
                linked.header(self.path,digest(invalid))

    def test_diskless_provider_never_enters_the_hosted_loader(self):
        data=self.image.copy()
        data[P+1500:P+1500+len(b"ryxunx-diskless-only")] = b"ryxunx-diskless-only"
        self.path.write_bytes(data)
        with self.assertRaisesRegex(ValueError,"diskless provider"):
            linked.header(self.path,digest(data))

    def test_io_calls_must_be_a_complete_group(self):
        entries = {name[1:]:TEXT+P+128+8*i
                   for i,name in enumerate(linked.MACHINE+linked.SERVICES)}
        entries["rx_fki_console_write"] = TEXT+P+400
        image = kernel(**entries)
        self.path.write_bytes(image)
        self.assertIn("RX_HAS_IO 1",linked.header(self.path,digest(image)))
        for symbol in linked.SERVICES:
            partial = entries.copy()
            del partial[symbol[1:]]
            image = kernel(**partial)
            self.path.write_bytes(image)
            with self.assertRaisesRegex(ValueError, "XNU I/O entry"):
                linked.header(self.path,digest(image))
        declared = (Path(__file__).resolve().parents[1]/"xnu/hosted-io.exports").read_text()
        public = linked.SERVICES[1:]+linked.BATTERY[1:]+linked.CHANNEL[:-1]+linked.HOSTCALL
        self.assertEqual(set(public),set(declared.splitlines()))
        self.assertEqual(len(public),len(declared.splitlines()))
        entries["rx_fki_battery_publish"] = TEXT+P+424
        image = kernel(**entries)
        self.path.write_bytes(image)
        with self.assertRaisesRegex(ValueError,"battery entry"):
            linked.header(self.path,digest(image))
        entries["ryxunx_power_read"] = TEXT+P+432
        image = kernel(**entries)
        self.path.write_bytes(image)
        self.assertIn("RX_HAS_BATTERY 1",linked.header(self.path,digest(image)))

    def test_xnuchan_requires_complete_distinct_entries(self):
        entries = {name[1:]:TEXT+P+128+8*i
                   for i,name in enumerate(linked.MACHINE+linked.SERVICES)}
        entries["rx_fki_console_write"] = TEXT+P+400
        def render(table):
            image = kernel(**table)
            self.path.write_bytes(image)
            return linked.header(self.path,digest(image))
        self.assertIn("RX_HAS_CHANNEL 0",render(entries))
        self.assertIn("RX_HAS_HOSTCALL 0",render(entries))
        self.assertIn("RX_HAS_HOSTCALL 1",render(dict(entries,linux64_hostcall=TEXT+P+336)))
        # The Mach-O reader discards addresses outside kernel space.
        self.assertIn("RX_HAS_HOSTCALL 0",render(dict(entries,linux64_hostcall=0)))
        for address in (CONST,HIB,TEXT+P+512,entries["rx_fki_console_write"]):
            with self.assertRaises(ValueError):
                render(dict(entries,linux64_hostcall=address))
        entries.update({name[1:]:TEXT+P+272+8*i for i,name in enumerate(linked.CHANNEL)})
        self.assertIn("RX_HAS_CHANNEL 1",render(entries))
        for name in linked.CHANNEL:
            broken = entries.copy()
            del broken[name[1:]]
            with self.assertRaisesRegex(ValueError,"XnuChan"):
                render(broken)
        for address in (CONST, entries["linux64_chan_open"], entries["rx_fki_console_write"]):
            entries["rx_fki_chan_dispatch"]=address
            with self.assertRaisesRegex(ValueError,"XnuChan"):
                render(entries)

    def test_hosted_pmap_requires_full_measured_group(self):
        entries = {name[1:]:TEXT+P+112+8*i for i,name in enumerate(
            linked.MACHINE+linked.SERVICES+linked.BATTERY+linked.MEMORY)}
        entries["rx_fki_console_write"] = TEXT+P+400

        def render(table):
            image = kernel(**table)
            self.path.write_bytes(image)
            return linked.header(self.path,digest(image))

        self.assertIn("RX_HAS_MEMORY 1",render(entries))
        old = dict(entries)
        del old[linked.MEMORY[0][1:]]
        header = render(old)
        self.assertIn("RX_HAS_MEMORY 0",header)
        self.assertNotIn("RX_XNU_pmap_next_page",header)
        for sym in linked.MEMORY[1:]:
            missing = dict(entries)
            del missing[sym[1:]]
            with self.subTest(symbol=sym), self.assertRaisesRegex(ValueError,"XNU memory entry"):
                render(missing)
        entries["pmap_free_pages"] = entries["pmap_valid_page"]
        with self.assertRaisesRegex(ValueError,"XNU memory entry"):
            render(entries)
        entries["pmap_free_pages"] = CONST+32
        with self.assertRaisesRegex(ValueError,"XNU memory entry"):
            render(entries)

    def test_per_cpu_bases_must_be_bounded_and_private(self):
        original = local_kernel()
        self.path.write_bytes(original)
        header = linked.header(self.path,digest(original))
        self.assertIn("RX_HAS_LOCAL 1",header)
        self.assertIn("RX_XNU_CPU_COUNT 0x18ULL",header)
        self.assertIn("RX_XNU_CPU_STRIDE 0x80ULL",header)
        for offset, fmt, value in ((0,"I",2),(4,"I",0),(4,"I",65536),
                                   (8,"I",28),(8,"I",257),(12,"I",128)):
            bad = original.copy()
            struct.pack_into("<"+fmt,bad,P+1536+offset,value)
            self.path.write_bytes(bad)
            with self.subTest(field=offset,value=value),self.assertRaisesRegex(ValueError,"per-CPU"):
                linked.header(self.path,digest(bad))
        for offset in (128,3584,3592):
            bad = original.copy()
            bad[4*P+offset] ^= 1
            self.path.write_bytes(bad)
            with self.subTest(pointer=offset),self.assertRaisesRegex(ValueError,"per-CPU"):
                linked.header(self.path,digest(bad))

    def test_thread_stack_must_be_distinct_and_late_read_only(self):
        def threaded(entries):
            # A second zero-filled page in the late-constant segment.
            data=local_kernel(**entries)
            for kind,pos,_ in m.commands(data,0,m.EXEC):
                if kind!=m.LC_SEGMENT:
                    continue
                name=data[pos+8:pos+24].rstrip(b"\0")
                if name==b"__DATA_CONST":
                    struct.pack_into("<Q",data,pos+32,2*P)
                if name==b"__LINKEDIT":
                    struct.pack_into("<Q",data,pos+24,CONST+2*P)
            self.path.write_bytes(data)
            return linked.header(self.path,digest(data))
        entries={name[1:]:TEXT+P+336+8*i for i,name in enumerate(linked.THREAD[:-1])}
        entries["kernel_stack_size"]=CONST+P+64
        self.assertIn("RX_HAS_THREADS 1",threaded(entries))
        old={name[1:]:entries[name[1:]] for name in linked.THREAD[3:]}
        self.assertIn("RX_HAS_THREADS 0",threaded(old))
        for missing in entries:
            with self.subTest(symbol=missing), self.assertRaises(ValueError):
                threaded({k:v for k,v in entries.items() if k!=missing})
        for address in (CONST+64,CONST+P+3,TEXT+2*P,CONST+2*P):
            with self.subTest(pointer=address),self.assertRaisesRegex(ValueError,"late stack size"):
                threaded(dict(entries,kernel_stack_size=address))

    def test_wrong_cpu_entry_layout_and_writable_code(self):
        for location,fmt,value in [(4,"I",0x100000c),(12,"I",m.FILESET),
                                   (32+56,"I",7),(6*P+8,"Q",CONST),
                                   (P+2048,"I",26),(6*P+len(linked.FUNCTIONS)*16+8,"Q",HIB)]:
            data = self.image.copy()
            struct.pack_into("<"+fmt,data,location,value)
            self.path.write_bytes(data)
            with self.subTest(location=location),self.assertRaises(ValueError):
                linked.header(self.path,digest(data))

    def test_reject_wrong_initial_pc_and_duplicate_pack(self):
        copy = self.image.copy()
        _, p, _ = next(item for item in m.commands(copy,0,m.EXEC) if item[0] == m.LC_THREAD)
        struct.pack_into("<Q",copy,p+144,HIB+P)
        with self.assertRaises(ValueError):
            m.pack(copy,digest(copy))
        outer = m.pack(self.image,digest(self.image))
        with self.assertRaises(ValueError):
            m.pack(outer,digest(outer))


if __name__ == "__main__":
    unittest.main()
