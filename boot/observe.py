# SPDX-License-Identifier: APSL-2.0
"""Classify early Darwin boot without equating the loader's jump with success.
Only addresses of the guest kernel's own exported diagnostics are inspected.
"""
import bisect
import os
import re
import struct
import sys
import tempfile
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

    def kernels():
        if struct.unpack_from("<I", image, 12)[0] == 2:
            yield 0
            return
        for cmd, pos in commands(0):
            if cmd != 0x80000035:
                continue
            entry = struct.unpack_from("<I", image, pos + 24)[0]
            if image[pos+entry:pos+entry+17] != b"com.apple.kernel\0":
                continue
            yield struct.unpack_from("<Q", image, pos + 16)[0]

    for inner in kernels():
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


def read_word(monitor, table, name, size="g"):
    if name not in table:
        return None
    raw = monitor.run("human-monitor-command", **{"command-line":f"x /1{size}x {table[name]:#x}"})
    match = re.search(r":\s+0x([0-9a-f]+)", raw)
    return int(match[1], 16) if match else None


def milestones(monitor, table):
    fields = {"ticks": ("_sched_tick", "w"), "tasks": ("_tasks_count", "w"),
              "cpus": ("_real_ncpus", "w"), "uuid": ("_gIOPlatformUUIDAndSerialDone", "b"),
              "tsc": ("_tscFreq", "g"), "rootdev": ("_rootdev", "w")}
    status = {label: read_word(monitor, table, *key) for label, key in fields.items()}
    vp = read_word(monitor, table, "_rootvp")
    if vp is not None:
        status["rootvp"] = int(vp != 0)
    if os.environ.get("XNU_DEVELOPMENT"):
        # Only presence, aggregate thread count and the selected XSAVE
        # format. Never log a pointer or any cryptographic state.
        crypto = read_word(monitor, table, "_g_crypto_funcs")
        if crypto is not None:
            status["crypto_registered"] = int(crypto != 0)
        if "_rx_provider_ready" in table:
            ready = read_word(monitor, table, "_rx_provider_ready", "w")
            if ready in (0,1):
                status["open_provider_ready"] = ready
        status["threads"] = read_word(monitor, table, "_threads_count", "w")
        status["opmask"] = read_word(monitor, table, "_fp_avx512_offset", "w")
    values = " ".join(f"{k}={v}" for k, v in status.items() if v is not None)
    if values:
        print("RX STATE", values, flush=True)
    if os.environ.get("XNU_DEVELOPMENT") and "_topoParms" in table:
        # First 16 uint32_t fields of x86_topology_parameters in 25.5.
        # Only inspect the diskless, self-built development kernel.
        address = table["_topoParms"]
        raw = monitor.run("human-monitor-command", **{"command-line":f"x /16wx {address:#x}"})
        words = [int(v, 16) for v in re.findall(r"0x([0-9a-f]{8})\b", raw)]
        if len(words) == 16 and any(words):
            print("RX TOPOLOGY llc_threads=%u llc_slots=%u smt=%u dies=%u "
                  "die_slots=%u threads=%u slots=%u cores=%u core_slots=%u" %
                  tuple(words[i] for i in (2, 3, 4, 8, 9, 12, 13, 14, 15)), flush=True)


def fault_site(line, table):
    """Recognize a known stop in this exact unslid public development build."""
    match = re.search(r"panic\(cpu \d+ caller 0x[0-9a-fA-F]+\): Kernel trap at "
                      r"0x([0-9a-fA-F]{16}), type = 14=page fault\b", line)
    start = table.get("_vm_map_store_crypto_init")
    if not match or not start:
        return None
    end = min((a for a in table.values() if a > start), default=start)
    if start <= int(match[1], 16) < min(end, start + 1024):
        return "vm_map_store_crypto_init"
    return None


def read_debug(monitor, table):
    def hmp(cmd):
        return monitor.run("human-monitor-command", **{"command-line":cmd})

    # Only read the bounded, early-boot log in this VM. No RAM snapshot.
    base = read_word(monitor, table, "_debug_buf_base") or 0
    ptr = read_word(monitor, table, "_debug_buf_ptr") or 0
    if not (0xffff800000000000 <= base < ptr and ptr-base <= 0x100000):
        return
    start = max(base, ptr-4096)
    raw = hmp(f"x /{ptr-start}bx {start:#x}")
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})\b", raw))
    for line in data.decode("utf8", "replace").splitlines():
        if os.environ.get("XNU_DEVELOPMENT") and fault_site(line, table):
            present = read_word(monitor, table, "_g_crypto_funcs")
            provider = "unknown" if present is None else ("present" if present else "absent")
            print("RX HALT vm_map_store_crypto_init page_fault provider="+provider, flush=True)
        if line.strip():
            print("XNU |", "".join(c if c.isprintable() else " " for c in line[:300]), flush=True)


def follow(folder, path):
    table = dict(symbols(path))
    addrs = sorted((a, s) for s, a in table.items())
    monitor = Monitor(folder)
    capture = os.environ.get("RX_FRAME_DIR")
    for delay in (1, 3, 6, 15, 20, 30, 45, 60, 120, 180):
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
            if pc >> 32:
                milestones(monitor, table)
        if delay == 6:
            read_debug(monitor, table)
        if os.environ.get("RX_POINTER") == "1" and delay in (15, 20, 30, 45, 60, 120):
            pointers = monitor.run("query-mice")
            absolute = any(item["current"] and item["absolute"] for item in pointers)
            if absolute:
                x = 8000 if delay in (15, 30, 60) else 24000
                monitor.run("input-send-event", events=[
                    {"type": "abs", "data": {"axis": "x", "value": x}},
                    {"type": "abs", "data": {"axis": "y", "value": 16000}}])
                print("RX POINTER submitted", x, flush=True)
                time.sleep(.25)
            else:
                print("RX POINTER tablet not active", flush=True)
        if capture and delay >= 6:
            # Opt-in for this isolated VM only. Never include frames in diagnostics.
            with tempfile.NamedTemporaryFile(dir=capture, suffix=".png", delete=False) as frame:
                try:
                    monitor.run("screendump", filename=frame.name, format="png")
                    print("RX FRAME", Path(frame.name).name, flush=True)
                except RuntimeError:
                    Path(frame.name).unlink(missing_ok=True)
                    print("RX FRAME unavailable", flush=True)


def observe(folder, path):
    try:
        follow(folder, path)
    except (OSError, ValueError, RuntimeError, struct.error) as exc:
        print("RX OBSERVER", type(exc).__name__, flush=True)


def main():
    observer = None
    for raw in sys.stdin.buffer:
        sys.stdout.buffer.write(raw)
        sys.stdout.buffer.flush()
        if (raw.startswith(b"Handing CPU") and observer is None
                and os.environ.get("INSTALL_VM") != "1"):
            observer = threading.Thread(target=observe, args=(Path(sys.argv[1]), Path(sys.argv[2])), daemon=True)
            observer.start()


if __name__ == "__main__":
    main()
