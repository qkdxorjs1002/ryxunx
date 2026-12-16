# ryxunx

Experimental x86_64 port of [xnulinux](https://github.com/AFK-surf/xnulinux)
for the GPD Pocket 4. Linux owns the devices. The target is Intel macOS
Tahoe. The hosted macOS desktop is **not bootable yet**.

The visible VM test boots **Linux** and exercises the FKI module, KMS presentation,
USB and touch input, and virtual network devices. It does not contain macOS.
Run only in an isolated development environment. No Apple installer, SDK, system
disk, or proprietary extension is included.

The Linux code is GPL-2.0-only. The xnu-vt patch is based on xnulinux by
Heyang Zhou and contributors. See `sources.env` and upstream's `LICENSE`.
