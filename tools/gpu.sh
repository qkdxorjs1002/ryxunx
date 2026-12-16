#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build xnulinux's patched Venus server under OUT, never in /usr/local.
set -euo pipefail
cd "$(dirname "$0")/.."
bash tools/fetch.sh
repo=$PWD
mkdir -p "${OUT:=$repo/build}/venus"
cd "$OUT/venus"
base=$PWD
v=7b0f9d6ad3a8aca067f086fd9999a37a167d3a6e
download() {
    local name=$1 sum=$2
    if [[ ! -f $name ]]; then
        curl --proto '=https' --proto-redir '=https' -fsSL "https://gitlab.freedesktop.org/virgl/$3" -o "$name.part"
        echo "$sum  $name.part" | sha256sum -c -
        mv "$name.part" "$name"
    fi
    echo "$sum  $name" | sha256sum -c -
}
download vr.tgz 28da94326eb37150971a958046658ac8675eeb7cdf9fb270f8c0a235639ba8c0 \
    "virglrenderer/-/archive/$v/virglrenderer-$v.tar.gz"
download proto.tgz c5a362ca28e0a35042db1baeadaf9183500b216841e49d72714b80bae50b4445 \
    "venus-protocol/-/archive/v1.1.3/venus-protocol-v1.1.3.tar.gz"
if [[ ! -d src ]]; then
    temp=$(mktemp -d "$base/src.XXXXXX")
    tar -xzf vr.tgz --strip-components=1 -C "$temp"
    dir="$temp/subprojects/venus-protocol-1.1.3"
    mkdir -p "$dir"
    tar -xzf proto.tgz --strip-components=1 -C "$dir"
    for p in "$repo"/upstream/gpu/venus/virglrenderer-patches/*.patch; do
        patch -d "$temp" --batch --fuzz=0 -p1 < "$p"
    done
    mv "$temp" src
fi
meson setup build src --prefix="$base/install" --libdir=lib --buildtype=release \
    --wrap-mode=nodownload -Dvenus=true -Drender-server-worker=process
ninja -j "${JOBS:-6}" -C build install
mkdir -p bridge-src
cp -R "$repo/upstream/gpu/xnu-drm/." "$base/bridge-src/"
# Stage the source in a private build directory and resolve the server there.
export LD_LIBRARY_PATH="$base/install/lib:${LD_LIBRARY_PATH:-/usr/lib}"
export PKG_CONFIG_PATH="$base/install/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
unset PKG_CONFIG_SYSROOT_DIR
export LIBRARY_PATH="$base/install/lib:${LIBRARY_PATH:-/usr/lib}"
make -B -C "$base/bridge-src" VIRGL=1 xnudrmd
make -B -C "$base/bridge-src" VIRGL=1 test-virgl 2>&1 | tee bridge.log
if grep -qi 'not tested' bridge.log; then echo 'Incomplete Venus tests' >&2; exit 1; fi
grep -Fqx 'rounds: ok' bridge.log
grep -Fqx 'device memory: ok' bridge.log
printf 'Venus service built in %s/bridge-src\n' "$base"
