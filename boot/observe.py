# SPDX-License-Identifier: APSL-2.0
"""Classify early Darwin boot without equating the loader's jump with success.
Only addresses of the guest kernel's own exported diagnostics are inspected.
"""
import bisect
import re
import struct
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from vm.observe import Monitor  # noqa: E402


def symbols(path):
    image = path.read_bytes()
    def commands(at):
        count = struct.unpack_from("<I", image, at + 16)[0]
        pos = at + 32
        for _ in range(count):
            cmd, size = struct.unpack_from("<II", image, pos)
            if size < 8 or size > len(image) - pos:
                raise ValueError("invalid command")
            yield cmd, pos
            pos += size

    for cmd, pos in commands(0):
        if cmd != 0x80000035:
            continue
        entry = struct.unpack_from("<I", image, pos + 24)[0]
        if image[pos+entry:pos+entry+17] != b"com.apple.kernel\0":
            continue
        inner = struct.unpack_from("<Q", image, pos + 16)[0]
        for kind, p in commands(inner):
            if kind != 2:
                continue
            off, count, strings, size = struct.unpack_from("<4I", image, p+8)
            if off+count*16 > len(image) or strings+size > len(image):
                raise ValueError("invalid symbol bounds")
            for i in range(count):
                idx, typ, _, _, addr = struct.unpack_from("<IBBHQ", image, off + i*16)
                if idx >= size or typ & 14 != 14 or addr < 0xffffff8000000000:
                    continue
                end = image.index(b"\0", strings+idx, strings+size)
                name = image[strings+idx:end].decode("ascii", "replace")
                yield name, addr


def read_debug(monitor, table):
    def hmp(cmd):
        return monitor.run("human-monitor-command", **{"command-line":cmd})

    def word(name):
        if name not in table:
            return 0
        raw = hmp(f"x /1gx {table[name]:#x}")
        match = re.search(r":\s+0x([0-9a-f]+)", raw)
        return int(match[1], 16) if match else 0

    # Only read the bounded, early-boot log in this VM. No RAM snapshot.
    base = word("_debug_buf_base")
    ptr = word("_debug_buf_ptr")
    if not (0xffff800000000000 <= base < ptr and ptr-base <= 0x100000):
        return
    start = max(base, ptr-4096)
    raw = hmp(f"x /{ptr-start}bx {start:#x}")
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})\b", raw))
    for line in data.decode("utf8", "replace").splitlines():
        if line.strip():
            print("XNU |", "".join(c if c.isprintable() else " " for c in line[:300]), flush=True)


def follow(folder, path):
    table = dict(symbols(path))
    addrs = sorted((a, s) for s, a in table.items())
    monitor = Monitor(folder)
    for delay in (1, 3, 6):
        time.sleep(delay)
        regs = monitor.run("human-monitor-command", **{"command-line":"info registers"})
        ip = re.search(r"(?:RIP|EIP)=([0-9a-fA-F]+)", regs)
        if ip:
            pc = int(ip[1], 16)
            idx = bisect.bisect_right(addrs, (pc, "\uffff")) - 1
            location = "outside kernel text"
            if idx >= 0 and pc-addrs[idx][0] < 65536:
                location = f"{addrs[idx][1]}+{pc-addrs[idx][0]:#x}"
            print("RX CPU", location, "mode=" + ("long" if pc>>32 else "early"), flush=True)
    read_debug(monitor, table)


def main():
    observer = None
    for raw in sys.stdin.buffer:
        sys.stdout.buffer.write(raw)
        sys.stdout.buffer.flush()
        if raw.startswith(b"Handing CPU") and observer is None:
            observer = threading.Thread(target=follow, args=(Path(sys.argv[1]), Path(sys.argv[2])), daemon=True)
            observer.start()


if __name__ == "__main__":
    main()
