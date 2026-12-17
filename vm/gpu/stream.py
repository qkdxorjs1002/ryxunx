#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Serve a single bridge test over an inherited AF_UNIX stream, never TCP."""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile


def stop(process):
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=3)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def start(lab, command):
    driver = os.environ["VK_DRIVER_FILES"]
    if not Path(driver).is_file() or not (lab/"server").is_file():
        raise RuntimeError("need the private renderer and a selected Vulkan ICD")
    if os.getuid() == 0:
        raise RuntimeError("run as the unprivileged lab user")
    with tempfile.TemporaryDirectory(dir=lab) as cache:
        host, peer = socket.socketpair(socket.AF_UNIX, socket.SOCK_STREAM)
        with host, peer:
            server = subprocess.Popen([lab/"server", "libvulkan.so.1", driver, cache],
                                      stdin=host, stdout=sys.stderr, start_new_session=False)
            host.close()
            try:
                if command:
                    if command[0] != "qemu-system-x86_64" or "-display" not in command:
                        raise RuntimeError("expected a visible ryxunx QEMU test")
                    fd = peer.fileno()
                    args = command + ["-chardev", f"socket,id=localmetal,fd={fd},server=off",
                                      "-device", "virtio-serial-pci,id=bridge,romfile=",
                                      "-device", "virtserialport,chardev=localmetal,bus=bridge.0,"
                                      "nr=1,name=org.ryxunx.m2v"]
                    client = subprocess.Popen(args, pass_fds=(fd,))
                else:
                    client = subprocess.Popen([lab/"client", lab/"fixture/panel.metallib",
                                               "host", "host"], stdin=peer)
                peer.close()
                try:
                    rc = client.wait(timeout=340 if command else 70)
                finally:
                    stop(client)
                status = server.wait(timeout=10)
                return rc or status
            finally:
                stop(server)


if __name__ == "__main__":
    os.umask(0o077)
    raise SystemExit(start(Path(os.environ["M2V"]), sys.argv[1:]))
