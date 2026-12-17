#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Dedicated test ICD. Preserve the stock guest and the host Dozen build.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
: "${RX_LAB:?}" "${ROOT:?}"
d=$RX_LAB/dozen
export BISON_PKGDATADIR=$ROOT/usr/share/bison
export C_INCLUDE_PATH=$ROOT/usr/include CPLUS_INCLUDE_PATH=$ROOT/usr/include
v=src/virtio/vulkan
src=$d/virt-src
[[ -d $src/$v && ! -L $src && -f $d/virt-install/lib/libvulkan_virtio.so ]] ||
    { echo 'Build the pinned Venus sources with gpu-build first.' >&2; exit 2; }
(
    cd "$src/$v"
    echo 'd7cc6a5402ebf951824119ba1855f59b853c08ff5a8f4a67443bf46f9d7a32c7  vn_renderer_virtgpu.c' | sha256sum -c -
    echo 'a009f478280eb95ce7cd19e2cb0cef267856e3adb5ec305010f61ebe5f5716b6  meson.build' | sha256sum -c -
)
identity=$(sha256sum host/venus-submit.patch |cut -c1-16)
dir=$d/submit-$identity
if [[ ! -e $dir ]]; then
    tmp=$(mktemp -d "$d/new-submit.XXXXXX")
    cp -a --reflink=auto "$src" "$tmp/src"
    patch --batch --fuzz=0 -d "$tmp/src" -p1 <host/venus-submit.patch
    sha256sum host/venus-submit.patch >"$tmp/patch.sha256"
    mv -T "$tmp" "$dir"
fi
[[ -d $dir && ! -L $dir && $(realpath "$dir") == "$dir" ]]
sha256sum -c "$dir/patch.sha256"
update_file() {
    if ! cmp -s "$1" "$2"; then install -m 600 "$1" "$2"; fi
}
update_file vm/gpu/submit.c "$dir/src/$v/ryxunx_submit.c"
update_file linux/rx_submit.h "$dir/src/$v/rx_submit.h"
cd "$dir"
if [[ ! -f build/build.ninja ]]; then
    meson setup build src --prefix="$dir/install" --libdir=lib --buildtype=release --wrap-mode=nodownload \
        -Dgallium-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
        -Dllvm=disabled -Dvideo-codecs= -Dbuild-tests=false -Dvulkan-drivers=virtio \
        -Dopengl=false -Dgles1=disabled -Dgles2=disabled
fi
ninja -j "${JOBS:-6}" -C build install
test -s install/lib/libvulkan_virtio.so
grep -aq 'RX DRM submitted calls=' install/lib/libvulkan_virtio.so
mkdir -p "$d/fki-icd"
install -m 600 install/lib/libvulkan_virtio.so "$d/fki-icd/libvulkan_virtio.so"
echo 'RX PASS isolated Venus ICD with FKI execution transport'
