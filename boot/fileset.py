#!/usr/bin/env python3
# SPDX-License-Identifier: APSL-2.0
"""Package an already linked x86_64 development kernel as an unslid Mach-O fileset.

One executable, no external extensions or unresolved binds. Preserve every
linked virtual address and leave instruction/data bytes unchanged. The fileset
catalog and empty prelink dictionary have dedicated, page-aligned storage.
This is only for a diskless lab VM, never for a system boot volume.
"""
from dataclasses import dataclass
import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.unseal import validate  # noqa: E402

PAGE = 4096
VM = 0xffffff8000000000
HEADER = struct.Struct("<8I")
SEG = struct.Struct("<II16s4Q4I")
SECTION = struct.Struct("<16s16sQQ8I")
MH_64, X86_64, EXEC, FILESET = 0xfeedfacf, 0x1000007, 2, 12
MEMBER = 0x80000000  # MH_DYLIB_IN_CACHE
LC_SYMTAB, LC_DYSYMTAB, LC_SEGMENT, LC_THREAD = 2, 11, 25, 5
LC_UUID, LC_VERSION, LC_ENTRY = 27, 50, 0x80000035


def check(ok, why):
    if not ok:
        raise ValueError(why)


def commands(data, start, kind):
    magic, cpu, sub, typ, n, size, flags, _ = HEADER.unpack_from(data, start)
    check((magic, cpu, sub, typ) == (MH_64, X86_64, 3, kind), "incompatible Mach-O")
    check(not (kind == EXEC and flags & MEMBER and start == 0), "already a fileset member")
    pos = start + HEADER.size
    end = pos + size
    check(n <= 4096 and end <= len(data), "truncated Mach-O")
    for _ in range(n):
        check(pos+8 <= end, "truncated command")
        cmd, length = struct.unpack_from("<II", data, pos)
        check(length >= 8 and not length % 8 and pos+length <= end, "bad command length")
        yield cmd, pos, length
        pos += length
    check(pos == end, "load command accounting")


@dataclass(frozen=True)
class Segment:
    name: bytes
    addr: int
    span: int
    offset: int
    size: int
    maxperm: int
    perm: int

    def command(self, sections=b""):
        return SEG.pack(LC_SEGMENT, SEG.size + len(sections), self.name, self.addr,
                        self.span, self.offset, self.size, self.maxperm, self.perm,
                        len(sections)//SECTION.size, 0) + sections


def nonoverlap(segments, memory):
    spans = sorted((s.addr, s.span) if memory else (s.offset, s.size)
                   for s in segments if s.span and (memory or s.size))
    for (start, size), (following, _) in zip(spans, spans[1:]):
        check(start+size <= following, "overlapping segment layout")


def pack(source, digest):
    validate(source, digest)
    body = bytearray(source)
    segments, single = {}, {}
    kalloc = set()
    init = None

    def move_offset(pos, length, *, optional=False):
        raw, = struct.unpack_from("<I", source, pos)
        check(not length or raw or optional, "missing file offset")
        check(raw+length <= len(body), "range beyond input")
        if raw:
            struct.pack_into("<I", body, pos, raw+PAGE)

    for kind, pos, length in commands(source, 0, EXEC):
        if kind != LC_SEGMENT:
            check(kind not in single, "duplicate load command")
            single[kind] = source[pos:pos+length]
        if kind == LC_SEGMENT:
            check(length >= SEG.size, "short segment")
            _, _, raw, addr, span, off, size, hi, initial, count, flags = SEG.unpack_from(body, pos)
            name = raw.rstrip(b"\0")
            check(name and name not in segments and SEG.size+count*SECTION.size == length,
                  "segment name or section count")
            check(VM+(1<<20) <= addr <= addr+span <= VM+(256<<20), "unexpected virtual range")
            check(not ((addr | span | off) & (PAGE-1)), "unaligned segment")
            check(size <= span and off+size <= len(source), "segment beyond kernel file")
            check(not initial & ~hi and not hi & ~7, "segment protection")
            segments[name] = Segment(name, addr, span, off+PAGE, size, hi, initial)
            struct.pack_into("<Q", body, pos+40, off+PAGE)
            for i in range(count):
                start = pos+SEG.size+i*SECTION.size
                sec, owner, va, length_, offset, _, _, nreloc, attrs, _, _, _ = SECTION.unpack_from(body, start)
                sec = sec.rstrip(b"\0")
                check(owner.rstrip(b"\0") == name and addr <= va <= va+length_ <= addr+span,
                      "section outside segment")
                if length_ and attrs & 255 not in (1, 12, 18):  # non-zerofill
                    check(offset == off+(va-addr) and offset+length_ <= off+size, "section file layout")
                    if name == b"__HIB" and sec == b"__text":
                        init = (va, va+length_)
                    if name == b"__DATA_CONST" and sec in (b"__kalloc_type", b"__kalloc_var"):
                        kalloc.add(sec)
                if offset:
                    move_offset(start+48, 0)
                move_offset(start+56, 8*nreloc)
        elif kind == LC_SYMTAB:
            check(length == 24, "symtab command")
            _, count, _, size = struct.unpack_from("<4I", body, pos+8)
            move_offset(pos+8, count*16)
            move_offset(pos+16, size)
        elif kind == LC_DYSYMTAB:
            check(length == 80, "dysymtab command")
            check(not struct.unpack_from("<I", source, pos+28)[0], "undefined kernel symbols")
            for i, stride in enumerate((8,56,4,4,8,8)):
                ptr = pos+32+8*i
                move_offset(ptr, struct.unpack_from("<I", source, ptr+4)[0]*stride)
        elif kind in (0x1e, 0x26, 0x29):  # split seg, function starts, data in code
            check(length == 16, "linkedit command")
            move_offset(pos+8, struct.unpack_from("<I", source, pos+12)[0])
        elif kind not in (LC_UUID, LC_VERSION, LC_THREAD, 0x2a):
            raise ValueError(f"unsupported link command {kind:#x}")
    check(all(c in single for c in (LC_SYMTAB, LC_DYSYMTAB, LC_THREAD, LC_UUID, LC_VERSION)),
          "incomplete kernel load commands")
    check(len(kalloc) == 2 and init, "missing startup sections")
    thr = single[LC_THREAD]
    check(len(thr) == 184 and struct.unpack_from("<II", thr, 8) == (4, 42), "Intel thread state")
    rip = struct.unpack_from("<Q", thr, 16+16*8)[0]
    check(init[0] == rip and rip < init[1], "unexpected initial program counter")
    nonoverlap(segments.values(), True)
    nonoverlap(segments.values(), False)
    text = segments[b"__TEXT"]
    check(text.offset == PAGE and text.size == text.span, "unexpected kernel header")
    check(not segments[b"__PRELINK_INFO"].span and not segments[b"__PRELINK_TEXT"].span,
          "prelinked extensions present")
    flags, = struct.unpack_from("<I", body, 24)
    struct.pack_into("<I", body, 24, flags | MEMBER)
    ident = hashlib.sha256(b"ryxunx single kernel fileset v1\0" + bytes.fromhex(digest)).digest()[:16]
    info = plistlib.dumps({"_PrelinkInfoDictionary": [], "_PrelinkKCID": ident}) + b"\0"
    check(len(info) <= PAGE, "prelink data too large")
    # pmap_lowmem_finalize releases the gaps both below and above
    # the kernel's text when coalescing mappings into 2 MiB pages.
    # Reserve distinct pages beyond the member. The outer Mach-O header
    # remains at file offset 0, the prelink section follows the member.
    limit = max(s.addr+s.span for s in segments.values())
    check(limit+2*PAGE <= VM+(256<<20), "no room for fileset metadata")
    header = Segment(b"__TEXT", limit, PAGE, 0, PAGE, 1, 1)
    file_end = (PAGE+len(body)+PAGE-1) & -PAGE
    catalog = Segment(b"__PRELINK_INFO", limit+PAGE, PAGE, file_end, PAGE, 3, 3)
    outline = [header, catalog]
    for seg in segments.values():
        if not seg.span:
            continue
        if seg.name == b"__TEXT":
            outline.append(Segment(b"__TEXT_EXEC", seg.addr, seg.span, seg.offset,
                                   seg.size, seg.maxperm, seg.perm))
        elif seg.name == b"__HIB":
            # The entry section starts at a page boundary. Separate the
            # executable entry from the remaining writable low-memory pages.
            front = (init[1]-seg.addr+PAGE-1) & -PAGE
            check(seg.addr == rip and 0 < front < seg.size, "unexpected HIB entry")
            outline.append(Segment(b"__HIB", seg.addr, front, seg.offset, front, 5, 5))
            outline.append(Segment(b"__HIB_DATA", seg.addr+front, seg.span-front,
                                   seg.offset+front, seg.size-front, 3, 3))
        else:
            outline.append(seg)
    nonoverlap(outline, True)
    nonoverlap(outline, False)
    section = SECTION.pack(b"__info", catalog.name, catalog.addr, len(info), catalog.offset,
                           0, 0, 0, 0, 0, 0, 0)
    outer = [s.command(section if s == catalog else b"") for s in outline]
    entry = b"com.apple.kernel\0"
    entry = entry.ljust((len(entry)+7) & -8, b"\0")
    outer.extend([struct.pack("<II16s", LC_UUID, 24, ident), single[LC_VERSION], thr,
                  struct.pack("<IIQQII", LC_ENTRY, 32+len(entry), text.addr, PAGE,
                              32, 0) + entry])
    cmds = b"".join(outer)
    h = HEADER.pack(MH_64, X86_64, 3, FILESET, len(outer), len(cmds), 0, 0)
    check(len(h)+len(cmds) <= PAGE, "fileset header overflow")
    result = (h+cmds).ljust(PAGE, b"\0") + body
    result = result.ljust(file_end, b"\0") + info.ljust(PAGE, b"\0")
    check(len(result) == file_end+PAGE, "unexpected fileset size")
    # The only changes permitted inside the kernel are command metadata.
    meta_end = HEADER.size + HEADER.unpack_from(source)[5]
    for seg in segments.values():
        begin = max(meta_end+PAGE, seg.offset)
        end = seg.offset+seg.size
        if begin < end:
            check(result[begin:end] == source[begin-PAGE:end-PAGE], "member contents changed")
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("--sha256", required=True)
    cli.add_argument("--output", type=Path, required=True)
    args = cli.parse_args()
    os.umask(0o077)
    check(args.source.is_file() and not args.source.is_symlink()
          and args.source.stat().st_size <= 128 << 20, "development kernel required")
    check(Path(__file__).resolve().parents[1] not in args.output.resolve().parents,
          "use a private output path outside Git")
    data = pack(args.source.read_bytes(), args.sha256)
    with args.output.open("xb") as output:
        output.write(data)
    print("RX FILESET members=1 kexts=0 kalloc=2 sha256=" + hashlib.sha256(data).hexdigest())


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, ValueError, struct.error) as exc:
        raise SystemExit(f"Kernel collection failed ({exc})")
