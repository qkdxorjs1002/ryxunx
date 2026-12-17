#!/usr/bin/env python3
# SPDX-License-Identifier: APSL-2.0
"""Bind the VM-only PE program to a specific public development XNU build."""
from pathlib import Path
import argparse
import hashlib
import os
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from boot.fileset import (EXEC, LC_SEGMENT, PAGE, SECTION, SEG, VM, Segment,
                          check, commands, nonoverlap)
from boot.observe import symbols
from tools.unseal import LIMIT, validate

FUNCTIONS = ("PE_init_platform", "PE_boot_args", "PE_parse_boot_argn",
             "SecureDTLookupEntry", "SecureDTGetProperty", "PE_current_console")
LATE = {"DTRootNode":8, "DTSize":8, "DTEnd":8, "DTInitialized":4}
DATA = ("version_major", *LATE)
MACHINE = ("_rx_fki_cpu_init", "_rx_fki_clock_init")
SERVICES = ("_rx_fki_io_activate", "_linux64_disk_rw", "_linux64_disk_size",
            "_linux64_disk_sync", "_linux64_input_read", "_linux64_net_recv",
            "_linux64_net_send")
BATTERY = ("_rx_fki_battery_publish", "_ryxunx_power_read")
CHANNEL = ("_linux64_chan_open", "_linux64_chan_close", "_linux64_chan_state",
           "_linux64_chan_read", "_linux64_chan_write", "_rx_fki_chan_dispatch")
HOSTCALL = ("_linux64_hostcall",)
THREAD = ("_rx_fki_stack_init", "_rx_fki_thread_step", "_rx_fki_thread_yield",
          "_Switch_context", "_Thread_continue", "_kernel_stack_size")
MEMORY = ("_rx_fki_memory_init", "_pmap_valid_page", "_pmap_free_pages",
          "_pmap_next_page", "_pmap_next_page_hi", "_pmap_next_page_large")
LOCAL = ("_rx_fki_bind_cpu", "_rx_fki_cpu_geometry", "_cpu_number", "_scdatas", "_cpu_data_ptr")
ALIAS = VM + 0x1a000000


def cpu_geometry(table, low, image, text, data, const):
    """Derive GS bases from compiler layout information in this exact build."""
    check(all(n in table for n in LOCAL), "incomplete XNU per-CPU symbols")
    bind, geometry, number, records, pointers = (table[n] for n in LOCAL)
    first, end = text[b"__TEXT"]
    check(all(first <= a < end and list(table.values()).count(a) == 1 for a in (bind,number)),
          "invalid XNU per-CPU code")
    check(geometry % 4 == 0 and low <= geometry <= low+len(image)-16 and
          (end <= geometry <= data.addr-16 or const.addr <= geometry <= const.addr+const.size-16),
          "invalid XNU per-CPU description")
    version, stride, count, self_offset = struct.unpack_from("<4I", image, geometry-low)
    check(version==1 and 1 <= count <= 256 and 64 <= stride <= 65536 and stride%8==0 and
          self_offset%8==0 and self_offset <= stride-8, "invalid XNU per-CPU geometry")
    check(records%64==0 and pointers%8==0 and
          data.addr <= records <= data.addr+data.size-count*stride and
          data.addr <= pointers <= data.addr+data.size-count*8 and
          (records+count*stride <= pointers or pointers+count*8 <= records),
          "invalid XNU per-CPU data bounds")
    check(struct.unpack_from("<Q",image,records-low+self_offset)[0]==records and
          struct.unpack_from(f"<{count}Q",image,pointers-low)==(records,)+(0,)*(count-1),
          "unexpected initial XNU per-CPU bindings")
    return {"CPU_COUNT":count,"CPU_STRIDE":stride}


def layout(image):
    segments = {}
    text = {}
    for kind, pos, length in commands(image, 0, EXEC):
        if kind != LC_SEGMENT:
            continue
        check(length >= SEG.size, "short segment")
        _, _, raw, va, span, offset, size, maxperm, perms, count, _ = SEG.unpack_from(image, pos)
        name = raw.rstrip(b"\0")
        check(name and name not in segments and SEG.size+count*SECTION.size == length,
              "segment name or section count")
        check(VM+0x100000 <= va <= va+span <= VM+0x10000000 and
              (va | span | offset) % PAGE == 0, "unaligned or invalid VM region")
        check(0 <= size <= span and offset+size <= len(image), "bad file range")
        check(not perms & ~maxperm and maxperm in (1, 3, 5), "invalid permissions")
        segments[name] = Segment(name, va, span, offset, size, maxperm, perms)
        for i in range(count):
            section = SECTION.unpack_from(image, pos + SEG.size + i*SECTION.size)
            sec, owner, addr, extent, start = section[:5]
            check(owner.rstrip(b"\0") == name and va <= addr <= addr+extent <= va+span,
                  "invalid section range")
            if name in (b"__TEXT", b"__HIB") and sec.rstrip(b"\0") == b"__text":
                # Intel XNU places memcpy and other early code in __HIB.
                # Its following boot tables and descriptors remain NX.
                check(name not in text and (perms == 5 or name == b"__HIB")
                      and section[8] & 0x80000000 and start == offset + addr-va and
                      start + extent <= offset + size and extent, "bad text section")
                text[name] = (addr, addr+extent)
            elif name == b"__HIB" and extent:
                check(name in text and addr >= (text[name][1]+PAGE-1) & -PAGE,
                      "HIB data overlaps text page")
    check(len(text) == 2 and all(x in segments for x in (b"__DATA", b"__DATA_CONST", b"__HIB", b"__LINKEDIT")),
          "expected XNU kernel layout")
    nonoverlap(segments.values(), memory=True)
    nonoverlap(segments.values(), memory=False)
    data = segments[b"__DATA"]
    check(data.perm == 3 and data.span, "expected writable non-executable kernel data")
    low = min(s.addr for s in segments.values() if s.span)
    high = max(s.addr+s.span for s in segments.values() if s.span)
    check(low == VM + 0x100000 and 0 < high-low <= LIMIT, "unexpected staging range")
    # Mirror macho_copy into the zero-filled region reserved by fki_image_reserve.
    staged = bytearray(high-low)
    for s in segments.values():
        if s.size:
            staged[s.addr-low:s.addr-low+s.size] = image[s.offset:s.offset+s.size]
    return low, staged, text, data, segments[b"__DATA_CONST"]


def header(path, expected):
    check(path.name in ("kernel.development", "kernel.compile-check") and path.is_file()
          and not path.is_symlink() and path.stat().st_size <= LIMIT, "expected local XNU build")
    image = path.read_bytes()
    validate(image, expected)
    check(b"ryxunx-diskless-only" not in image and b"_rx_provider_ready" not in image,
          "diskless provider requires the development VM")
    check(b"Darwin Kernel Version 25.5.0:" in image, "unexpected development kernel version")
    low, staged, text, data, const = layout(image)
    first, end = text[b"__TEXT"]
    hib, hib_end = text[b"__HIB"]
    required = {"_"+n for n in FUNCTIONS+DATA}
    table = {}
    for name, address in symbols(path):
        if name in required or name == "_rx_fki_console_write" or name in MACHINE + SERVICES + BATTERY + MEMORY + LOCAL + CHANNEL + HOSTCALL + THREAD:
            check(name not in table, "ambiguous kernel entry")
            table[name] = address
    check(required <= set(table), "missing platform symbols")
    check(all(first <= table["_"+name] < end for name in FUNCTIONS), "unexpected PE entry")
    console = table.get("_rx_fki_console_write")
    check(console is None or first <= console < end, "unexpected XNU console entry")
    machine = [table[n] for n in MACHINE if n in table]
    if machine:
        check(len(set(machine)) == len(MACHINE) and
              all(first <= a < end and list(table.values()).count(a) == 1 for a in machine),
              "incomplete or invalid XNU machine entry")
    services = [table[n] for n in SERVICES if n in table]
    if services:
        check(console and machine and len(set(services)) == len(SERVICES) and
              all(first <= a < end and list(table.values()).count(a) == 1 for a in services),
              "incomplete or invalid XNU I/O entry")
    rpc = table.get(HOSTCALL[0])
    if rpc is not None:
        check(services and first <= rpc < end and list(table.values()).count(rpc) == 1,
              "invalid XNU hostcall entry")
    channel = [table[n] for n in CHANNEL if n in table]
    if channel:
        check(services and len(set(channel)) == len(CHANNEL) and
              all(first <= a < end and list(table.values()).count(a) == 1 for a in channel),
              "incomplete or invalid XnuChan entries")
    battery = [table[n] for n in BATTERY if n in table]
    if battery:
        check(services and len(set(battery)) == len(BATTERY) and
              all(first <= a < end and list(table.values()).count(a) == 1 for a in battery),
              "incomplete or invalid battery entry")
    # Old builds also contain the standard pmap routines. Only the
    # presence of the hosted memory initializer enables this path.
    memory = MEMORY[0] in table
    if memory:
        check(battery and all(n in table and first <= table[n] < end and
                              list(table.values()).count(table[n]) == 1 for n in MEMORY),
              "incomplete or invalid XNU memory entry")
    else:
        for n in MEMORY:
            table.pop(n, None)
    local = {}
    if LOCAL[0] in table or LOCAL[1] in table:
        check(memory, "per-CPU entry requires hosted memory")
        local = cpu_geometry(table,low,staged,text,data,const)
    else:
        for n in LOCAL:
            table.pop(n,None)
    page = table["_DTRootNode"] & -PAGE
    threads = any(n in table for n in THREAD[:3])
    if threads:
        check(local and services and all(n in table for n in THREAD) and
              all(first<=table[n]<end and list(table.values()).count(table[n])==1 for n in THREAD[:-1]),
              "incomplete or invalid XNU thread entry")
        stack_size = table["_kernel_stack_size"]
        stack_page = stack_size & -PAGE
        check(stack_page!=page and stack_size%8==0 and const.addr<=stack_page and
              stack_page+PAGE<=const.addr+const.span and list(table.values()).count(stack_size)==1 and
              staged[stack_size-low:stack_size-low+8]==bytes(8),"invalid late stack size")
        local["STACK_PAGE"]=stack_page
    else:
        for n in THREAD:
            table.pop(n,None)
    check(const.addr <= page and page + PAGE <= const.addr + const.span and const.perm == 1,
          "unexpected late-read-only segment")
    fields = sorted((table["_"+k], size) for k, size in LATE.items())
    check(all(page <= a and a+n <= page+PAGE and not a % n for a,n in fields) and
          all(a+n <= b for (a,n), (b,_) in zip(fields,fields[1:])),
          "unsupported late-read-only DT fields")
    version = table["_version_major"] - low
    check(0 <= version <= len(staged)-4 and struct.unpack_from("<I", staged, version)[0] == 25,
          "incorrect Darwin version")
    check(path.read_bytes() == image, "kernel changed during measurement")
    digest = ",".join(hex(v) for v in hashlib.sha256(staged).digest())
    entries = {"LOW":low, "BYTES":len(staged), "CODE":first & -PAGE,
               "HIB":hib & -PAGE, "HIB_END":(hib_end+PAGE-1) & -PAGE,
               "CODE_END":(end+PAGE-1) & -PAGE, "RW":data.addr, "RW_END":data.addr+data.span,
               "TREE_ALIAS":ALIAS, "LATE":page, **local, **{k[1:]:v for k,v in table.items()}}
    return ("#define RX_LINKED 1\n#define RX_STAGED_SHA256 {" + digest + "}\n" +
            f"#define RX_HAS_CONSOLE {int(console is not None)}\n" +
            f"#define RX_HAS_MACHINE {int(bool(machine))}\n" +
            f"#define RX_HAS_IO {int(bool(services))}\n" +
            f"#define RX_HAS_CHANNEL {int(bool(channel))}\n" +
            f"#define RX_HAS_HOSTCALL {int(rpc is not None)}\n" +
            f"#define RX_HAS_BATTERY {int(bool(battery))}\n" +
            f"#define RX_HAS_MEMORY {int(memory)}\n" +
            f"#define RX_HAS_LOCAL {int(bool(local))}\n" +
            f"#define RX_HAS_THREADS {int(threads)}\n" +
            "".join(f"#define RX_XNU_{key} {value:#x}ULL\n"
                    for key, value in sorted(entries.items())))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path)
    args = cli.parse_args()
    mode = os.environ.get("RX_LINKED", "0")
    check(mode in ("0", "1"), "RX_LINKED must be 0 or 1")
    if mode == "1":
        data = header(Path(os.environ["XNU_IMAGE"]), os.environ["XNU_SHA256"])
        print("RX measured self-built Darwin 25 development kernel for VM-only platform test")
    else:
        data = ("#define RX_LINKED 0\n#define RX_HAS_CONSOLE 0\n#define RX_HAS_MACHINE 0\n"
                "#define RX_HAS_IO 0\n#define RX_HAS_BATTERY 0\n#define RX_HAS_MEMORY 0\n"
                "#define RX_HAS_LOCAL 0\n#define RX_HAS_CHANNEL 0\n#define RX_HAS_HOSTCALL 0\n"
                "#define RX_HAS_THREADS 0\n")
    args.output.write_text(data, encoding="ascii")
