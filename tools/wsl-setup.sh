#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Populate an isolated Debian 13 build and VM environment. Does not install
# packages, register services, change groups or load modules on the host.
set -euo pipefail
umask 077
export PATH=/usr/local/bin:/usr/bin:/usr/sbin:/bin:/sbin LC_ALL=C
cd "$(dirname "$0")/.."
source /etc/os-release
[[ $EUID != 0 && $ID == debian && $VERSION_ID == 13 && $(uname -m) == x86_64 ]] ||
    { echo 'Requires an unprivileged x86_64 Debian 13 WSL session.' >&2; exit 1; }
for tool in curl make git gcc g++ cpio sed patch xz pkg-config depmod modprobe apt-get dpkg-deb; do
    command -v "$tool" >/dev/null || { echo "Missing prerequisite $tool" >&2; exit 1; }
done
lab=${RX_LAB:-$HOME/ryxunx-lab}
[[ $lab == "$HOME/"* && $lab =~ ^/[a-zA-Z0-9_/.-]+$ && $(realpath -m "$lab") == "$lab" ]] ||
    { echo 'Use a new Linux home directory without spaces.' >&2; exit 1; }
root=$lab/sysroot
if [[ -e $lab && ! -f $lab/.ryxunx-installing ]]; then
    echo "Will not replace $lab. For an existing lab run Run-VM.cmd probe." >&2
    exit 1
fi
mkdir -p "$lab"
touch "$lab/.ryxunx-installing"
mkdir -p "$lab"/{archives/partial,lists/partial,sysroot,runtime,fontcache,out}
# Keep apt's signature and package hash verification enabled. Use only the
# configured Debian repositories. No apt hooks for package installation run.
opts=(-o Dir::State::lists="$lab/lists" -o Dir::Cache="$lab" -o Dir::Cache::archives="$lab/archives"
      -o Debug::NoLocking=1)
apt-get "${opts[@]}" -o APT::Update::Error-Mode=any update
packages=(
    busybox-static pahole zstd
    qemu-system-x86 qemu-system-gui qemu-system-modules-opengl qemu-system-data
    x11-utils fonts-dejavu-core fonts-dejavu-mono adwaita-icon-theme ovmf
    acpica-tools gnu-efi mtools dosfstools clang lld llvm openssl libssl-dev
    libdrm-dev libelf-dev libvulkan-dev mesa-vulkan-drivers vulkan-tools
    bluez bluez-test-tools libbluetooth-dev hostapd iw wireless-regdb
    python3 python3-pil python3-fsapfs 7zip dmg2img libarchive-tools xorriso wpasupplicant iproute2
    meson ninja-build glslang-tools libepoxy-dev libgbm-dev libegl-dev libx11-dev
    directx-headers-dev/trixie-backports python3-packaging python3-ply
    python3-pycparser python3-mako python3-yaml python3-setuptools
    bison flex libexpat1-dev libzstd-dev zlib1g-dev
)
for pkg in linux-image-amd64 linux-headers-amd64; do
    dep=$(apt-cache "${opts[@]}" depends "$pkg" | awk '/^  Depends: linux-(image|headers)-[0-9]/{print $2;exit}')
    [[ $dep == linux-*-amd64 ]] || { echo "Missing $pkg package index." >&2; exit 1; }
    packages+=("$dep")
done
# Always extract the headers' matching common tree and kbuild tools too.
abi=${dep#linux-headers-}
packages+=("linux-headers-${abi%-amd64}-common" "linux-kbuild-${abi%-amd64}")
apt-get "${opts[@]}" \
    --download-only --no-install-recommends --reinstall -y install "${packages[@]}"
for archive in "$lab"/archives/*.deb; do dpkg-deb -x "$archive" "$root"; done
if [[ ! -e $root/lib ]]; then ln -s usr/lib "$root/lib"; fi
[[ -r $root/boot/vmlinuz-$abi && -r $root/usr/src/linux-headers-$abi/Module.symvers ]]
depmod -b "$root" "$abi"
sed -i "s|^include /usr/src/|include $root/usr/src/|" "$root/usr/src/linux-headers-$abi/Makefile"
sed -i '1s|^#! */usr/bin/python3$|#!/usr/bin/env python3|' "$root/usr/bin/meson"
PATH="$root/usr/bin:$PATH" PYTHONPATH="$root/usr/lib/python3/dist-packages" \
    LD_LIBRARY_PATH="$root/usr/lib/x86_64-linux-gnu" "$root/usr/bin/meson" --version
printf '<fontconfig><dir>%s</dir><cachedir>%s</cachedir></fontconfig>\n' \
    "$root/usr/share/fonts" "$lab/fontcache" >"$lab/fonts.conf"
printf '%s\n' "$abi" >"$lab/kernel-version"
export XNU_SRC=$lab/xnu
bash tools/fetch.sh --xnu
RX_LAB="$lab" bash tools/wsl-lab.sh probe tcg
mv "$lab/.ryxunx-installing" "$lab/.ryxunx-ready"
echo "Ready for Run-VM.cmd in $lab"
