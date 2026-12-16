#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# WSL build. No driver installation. The shader is the same as upstream's.
set -euo pipefail
cd "$(dirname "$0")/.."
bash tools/fetch.sh
dest=$PWD/build/windows
mkdir -p "$dest/include"
cp -r "${ROOT:-}/usr/include/"{vulkan,vk_video} "$dest/include/"
cp upstream/gpu/venus/test/compute.c "$dest/"
patch -s -d "$dest" -p1 --fuzz=0 < host/compute-windows.patch
glslangValidator -V upstream/gpu/venus/test/compute.comp -o "$dest/compute.spv"
x86_64-w64-mingw32-gcc-posix -O2 -static -I"$dest/include" "$dest/compute.c" -o "$dest/compute.exe"
