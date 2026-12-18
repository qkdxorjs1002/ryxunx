#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise the Intel Metal plugin's real C bridge in an isolated lab.
# Only a private socket pair connects the guest and the test process.
set -euo pipefail
umask 077
: "${RX_LAB:?}" "${ROOT:?}" "${OUT:?}"
[[ $EUID != 0 && -c /dev/dxg && -r /usr/lib/wsl/lib/libd3d12.so ]] || exit 1
cd "$(dirname "$0")/.."
repo=$PWD
export M2V=$RX_LAB/air-test
export CARGO_HOME=$M2V/cargo CARGO_BUILD_JOBS=${JOBS:-6}
export PATH=$M2V/rust/bin:$PATH LD_LIBRARY_PATH=/usr/lib/wsl/lib:$LD_LIBRARY_PATH
mkdir -p "$M2V"
icd=$RX_LAB/dozen/install/share/vulkan/icd.d/dzn_icd.x86_64.json
[[ -r $icd ]] || { echo 'Run Run-VM.cmd gpu-build first' >&2; exit 1; }
export VK_DRIVER_FILES=$icd LD_LIBRARY_PATH=$RX_LAB/dozen/install/lib:$LD_LIBRARY_PATH
b=$M2V/gpu/xnu-cpu-metal/src/xnu-m2v-bridge
lib=$b/target/release

# Install only the three hashed Rust components in this lab's private tree.
# No rustup default, system PATH, package manager or login file changes.
toolchain() (
    mkdir -p "$M2V/downloads"
    cd "$M2V/downloads"
    for tool in cargo rust-std rustc; do
        name=$tool-1.100.0-x86_64-unknown-linux-gnu
        case $tool in
            rustc) sha=f1d0b1dec81dab6f523cd098507763487b0d4bd7fd2c87582f154128719be03b ;;
            cargo) sha=7e29ce07d7c6e92d1826870575ba27d57fff6cb3e754aa57d99099cb88fab35d ;;
            rust-std) sha=4591b6486594ded52ecd6135db95bf9355bbd3ca7a380888b141528bbcf9a5d4 ;;
        esac
        if [[ ! -e $name.tar.xz ]]; then
            curl --proto '=https' --proto-redir '=https' -fLsS --retry 3 \
                "https://static.rust-lang.org/dist/2026-11-12/$name.tar.xz" -o "$name.tar.xz.part"
            echo "$sha  $name.tar.xz.part" | sha256sum -c -
            mv "$name.tar.xz.part" "$name.tar.xz"
        fi
        echo "$sha  $name.tar.xz" | sha256sum -c -
        tmp=$(mktemp -d "$M2V/downloads/unpack.XXXXXX")
        tar -xJf "$name.tar.xz" -C "$tmp"
        bash "$tmp/$name/install.sh" --prefix="$M2V/rust" --disable-ldconfig > "$tool.log" 2>&1 || { tail -5 "$tool.log";exit 1; }
        rm -rf -- "$tmp"
    done
    "$M2V/rust/bin/rustc" --version
    "$M2V/rust/bin/cargo" --version
)
bridge() (
    rev=d9236a8a11d3b90a1aa27b54e2d74d3891c4d2e5
    mkdir -p "$M2V"
    if [[ ! -d $M2V/metal2vulkan/.git ]];then
        git init -q "$M2V/metal2vulkan"
        git -C "$M2V/metal2vulkan" fetch --depth=1 https://github.com/steelbrain/metal2vulkan.git "$rev"
    fi
    test "$(git -C "$M2V/metal2vulkan" rev-parse "$rev^{commit}")" = "$rev"
    cd "$M2V"
    if [[ ! -d gpu ]]; then
        new=$(mktemp -d "$M2V/src.XXXXXX")
        mkdir -p "$new/xnu-cpu-metal/src/metal2vulkan"
        dest="$new/xnu-cpu-metal/src"
        git -C metal2vulkan archive "$rev" |tar -xf - -C "$dest/metal2vulkan"
        for diff in "$repo"/upstream/gpu/xnu-cpu-metal/patches/metal2vulkan/*.patch; do
            patch -s --batch --fuzz=0 -d "$dest/metal2vulkan" -p1 < "$diff"
        done
        cp -R "$repo/upstream/gpu/xnu-cpu-metal/src/xnu-m2v-bridge" "$dest/"
        echo "$rev" >"$new/revision"
        mv "$new" gpu
    fi
    cd "$M2V/gpu/xnu-cpu-metal/src/xnu-m2v-bridge"
    test "$(cat "$M2V/gpu/revision")" = "$rev"
    cp "$repo/vm/gpu/bridge.lock" Cargo.lock
    cargo build --locked --release --manifest-path Cargo.toml > "$M2V/bridge-build.log" 2>&1 || { tail -23 "$M2V/bridge-build.log"; exit 1; }
    tail -3 "$M2V/bridge-build.log"
)
fixture() (
mkdir -p "$M2V/fixture"
cat > "$M2V/fixture/Cargo.toml" <<'TOML'
[package]
name="ryxunx-air"
version="0.1.0"
edition="2021"
[[bin]]
name="air-pack"
path="fixture.rs"
[dependencies]
metal2vulkan-devtools={path="../gpu/xnu-cpu-metal/src/metal2vulkan/crates/metal2vulkan-devtools"}
TOML
cp vm/gpu/fixture.rs "$M2V/fixture/"
for stage in vertex fragment words; do
    llvm-as "vm/gpu/$stage.air.ll" -o "$M2V/fixture/$stage.bc"
done
cd "$M2V/fixture"
cp "$repo/vm/gpu/fixture.lock" Cargo.lock
cargo run --quiet --locked --manifest-path Cargo.toml -- vertex.bc fragment.bc words.bc panel.metallib
)
clients() (
    cd "$repo"
    w=$(mktemp -d "$M2V/wire.XXXXXX")
    cp -R "$repo/upstream/gpu/xnu-m2v-remote/." "$w/"
    patch --batch --fuzz=0 -p1 -d "$w" < "$repo/host/m2v-stream.patch"
    patch --batch --fuzz=0 -p1 -d "$w" < "$repo/host/m2v-wait.patch"
    patch --batch --fuzz=0 -p1 -d "$w" < "$repo/host/m2v-timeout.patch"
    python3 "$w/gen.py" "$b/include/xnu_m2v.h" >/dev/null
    flags=(-std=gnu11 -O2 -Wall -Wno-discarded-qualifiers -Wno-unused-function -I"$b/include" -I"$w" -pthread)
    cc "${flags[@]}" "$w/server.c" -L"$lib" -Wl,-rpath,"$lib" -lxnu_m2v -o "$M2V/server"
    cc "${flags[@]}" -static "$w/client.c" "$repo/vm/gpu/bridge.c" -o "$M2V/client"
    if nm -D "$M2V/server" | grep -qE ' (bind|listen|connect)@'; then
        echo 'Unexpected network API in private renderer' >&2; exit 1
    fi
    echo 'RX PASS local-only stream executables'
)

case ${1:-} in
    gpu-air-build)
        bash tools/fetch.sh
        if ! [[ -x $M2V/rust/bin/rustc && -x $M2V/rust/bin/cargo ]] ||
           ! "$M2V/rust/bin/rustc" --version | grep -Fq 'rustc 1.100.0 '; then
            toolchain
        fi
        bridge
        fixture
        clients
        mkdir -p "$M2V/cache"
        cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$b/include" vm/gpu/bridge.c -L"$lib" -lxnu_m2v -Wl,-rpath,"$lib" -o "$M2V/bridge"
        timeout 75 "$M2V/bridge" "$M2V/fixture/panel.metallib" "$VK_DRIVER_FILES" "$M2V/cache" 2>&1 | tee "$M2V/device.log" |tail -22
        timeout 80 python3 vm/gpu/stream.py
        ;;
    gpu-air)
        [[ -x $M2V/client && -x $M2V/server && -s $M2V/fixture/panel.metallib &&
           -r $lib/libxnu_m2v.so ]] || { echo 'Run Run-VM.cmd gpu-air-build first' >&2; exit 1; }
        export RX_M2V=1
        bash vm/build.sh
        exec bash vm/run.sh
        ;;
    *) exit 2 ;;
esac
