# SPDX-License-Identifier: APSL-2.0
"""Derive XNU's local non-lazy pointer relocations for the x86_64 loader."""
import hashlib
import struct

from boot.fileset import (EXEC, FILESET, LC_DYSYMTAB, LC_ENTRY, LC_SEGMENT,
                          SECTION, SEG, VM, check, commands)

S_NON_LAZY_SYMBOL_POINTERS = 6
INDIRECT_SYMBOL_LOCAL = 0x80000000
INDIRECT_SYMBOL_ABS = 0x40000000


def kernel_offsets(blob):
    """Return the kernel's file header and pointers handled by kcgen."""
    if blob[-32:-24] != b"XNU86KC\0":
        return 0, None
    size, span, flag = struct.unpack_from("<3Q", blob, len(blob)-24)
    check(not flag and size+span+32 == len(blob) and span >= 56, "bad side table")
    base, length, head, _, _, n = struct.unpack_from("<6Q",blob,size+8)
    check(56 + 4*n == span and length == size and base <= head < base+size, "invalid slide table")
    applied = {base+(offset & 0x7fffffff) for (offset,) in
               struct.iter_unpack("<I",memoryview(blob)[size+56:-32])}
    for cmd, pos, sz in commands(blob,head-base,FILESET):
        if cmd == LC_ENTRY:
            loc, label = struct.unpack_from("<QI",blob,pos+16)
            if blob[pos+label:pos+sz].rstrip(b"\0") == b"com.apple.kernel":
                return loc, applied
    raise ValueError("missing kernel header")


def local_pointers(blob):
    """Classic local relocations do not always include __got entries.

    Process only the public kernel's S_NON_LAZY_SYMBOL_POINTERS sections
    explicitly marked local in LC_DYSYMTAB. Never infer pointers by scanning
    bytes. Absolute symbols must not slide. A covered slot must slide once.
    """
    header, applied = kernel_offsets(blob)
    regions, tables, dyld = [], [], None
    writable = None
    for cmd, pos, n in commands(blob,header,EXEC):
        if cmd == LC_DYSYMTAB:
            check(n == 80 and not dyld,"invalid dynamic symbol table")
            dyld = struct.unpack_from("<6I",blob,pos+56)
        if cmd != LC_SEGMENT:
            continue
        check(n >= SEG.size,"short segment")
        _, _, name, va, size, file, length, _, prot, count, _ = SEG.unpack_from(blob,pos)
        check(n == SEG.size+count*SECTION.size and length <= size and
              (not length or file+length <= len(blob)), "invalid XNU segment")
        if not size:
            continue
        regions.append((va,va+size))
        if prot & 2 and writable is None:
            writable = va
        for j in range(count):
            sec, owner, addr, span, offset, _, _, _, flags, start, _, _ = SECTION.unpack_from(
                blob,pos+SEG.size+SECTION.size*j)
            if (flags & 255) != S_NON_LAZY_SYMBOL_POINTERS:
                continue
            check(owner == name and name.rstrip(b"\0") in (b"__DATA_CONST", b"__DATA") and
                  not prot & 4 and va <= addr and addr+span <= va+length and
                  addr % 8 == span % 8 == 0 and file+addr-va == offset,
                  "non-lazy pointer section outside kernel data")
            tables.append((addr,offset,span//8,start))
    check(dyld and writable,"missing kernel relocations")
    table, total, _, _, local, count = dyld
    check(table+4*total <= len(blob) and total <= 1000000, "truncated indirect symbols")
    if applied is None:
        check(local+8*count <= len(blob) and count <= 2000000, "truncated local relocations")
        applied = {writable+off for off, flags in
                   struct.iter_unpack("<iI", memoryview(blob)[local:local+8*count])
                   if not flags & (1<<24)}
    extra = {}
    for va, file, slots, first in tables:
        check(first+slots <= total and slots <= 65536,"bad indirect symbol range")
        for i in range(slots):
            index, = struct.unpack_from("<I",blob,table+(first+i)*4)
            target, = struct.unpack_from("<Q",blob,file+i*8)
            entry = va+i*8
            if index & INDIRECT_SYMBOL_ABS:
                continue
            if entry in applied:
                continue
            check(index == INDIRECT_SYMBOL_LOCAL, "unbound external pointer")
            if not target:
                continue
            check(any(a <= target < b for a,b in regions) and
                  VM <= entry < VM+(1<<31) and entry not in extra,"invalid local pointer")
            extra[entry] = target
    return sorted(extra.items())


def generate(blob, path):
    pointers = local_pointers(blob)
    with path.open("x",encoding="ascii") as out:
        out.write("/* Generated from one local build. Private VM use only. */\n")
        out.write("static const u8 rx_image_hash[32] = {")
        out.write(",".join(map(str, hashlib.sha256(blob).digest())))
        out.write("};\nstatic const struct rx_got_entry rx_got[] = {\n")
        for addr, target in pointers:
            out.write(f"  {{0x{addr-VM:x}, 0x{target:x}ULL}},\n")
        out.write("};\n")
    print("RX VERIFIED supplemental local pointer slots",len(pointers))
