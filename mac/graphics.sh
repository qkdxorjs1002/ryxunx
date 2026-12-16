#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build Intel-only Darwin components. No changes to the host's installed
# frameworks or display services. No lavapipe fallback in this bundle.
set -euo pipefail
cd "$(dirname "$0")/.."
bash tools/fetch.sh
repo=$PWD
mkdir -p "${OUT:=$PWD/build}/graphics"
out=$(cd "$OUT/graphics" && pwd)
sdk=$(xcrun --sdk macosx --show-sdk-path)
src=$repo/upstream/gpu/xnu-cpu-metal/src
plugin=$src/xnu-cpu-metal-bundle
flags=(-arch x86_64 -O2 -std=c++20 -fobjc-arc -isysroot "$sdk"
    -F"$sdk/System/Library/PrivateFrameworks" -I"$src/xnu-m2v-bridge/include" -I"$plugin")
sed 's/\.aarch64\.json/.x86_64.json/g' "$plugin/XnuCpuMetalPlugin.mm" > "$out/plugin.mm"
xcrun clang++ "${flags[@]}" -c "$out/plugin.mm" -o "$out/plugin.o"
lipo "$out/plugin.o" -verify_arch x86_64
if [[ ${1:-} == --compile ]]; then exit 0; fi

# Preserve upstream's source tree and pin dependencies independently of
# the arm64e builds. Apple Silicon builds require the x86_64 Rust target.
work=$(mktemp -d "$out/work.XXXXXX")
cd "$work"
checkout() {
    git init -q "$1"
    git -C "$1" fetch --depth 1 "https://github.com/$2.git" "$3"
    git -C "$1" checkout -q --detach "$3"
    [[ $(git -C "$1" rev-parse HEAD) == "$3" ]]
}
checkout metal2vulkan steelbrain/metal2vulkan d9236a8a11d3b90a1aa27b54e2d74d3891c4d2e5
checkout Vulkan-Loader KhronosGroup/Vulkan-Loader fa218055ff4948b159f31d43f800c808a13d51df
checkout Vulkan-Headers KhronosGroup/Vulkan-Headers 6802bb4733b63ed5efd3adb308a6c885ef180ea1
for diff in "$repo"/upstream/gpu/xnu-cpu-metal/patches/metal2vulkan/*.patch; do
    patch -s -f -d metal2vulkan -p1 < "$diff"
done
cp -R "$src/xnu-m2v-bridge" .
cargo build --release --target x86_64-apple-darwin --manifest-path xnu-m2v-bridge/Cargo.toml
cmake -S Vulkan-Headers -B headers -G Ninja -DCMAKE_INSTALL_PREFIX="$work/deps"
cmake --build headers --target install
cmake -S Vulkan-Loader -B loader -G Ninja -DCMAKE_OSX_ARCHITECTURES=x86_64 \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$work/deps" \
    -DVULKAN_HEADERS_INSTALL_DIR="$work/deps" -DBUILD_TESTS=OFF \
    -DSYSCONFDIR=/Library/GPUBundles/XnuCpuMetal.bundle/Contents/Resources
cmake --build loader --target install
mkdir gpu
cp -R "$repo/upstream/gpu/venus" "$repo/upstream/gpu/xnu-drm" gpu/
patch -s -f -d gpu/venus -p1 < "$repo/host/venus-intel.patch"
mkdir mesa
curl -fLSs --retry 3 https://archive.mesa3d.org/mesa-26.3.1.tar.xz -o mesa/mesa-26.3.1.tar.xz
echo "4e4e438eac7b840a9383988cbb7c08dad8041da544b9319fc26d319fa7348961  mesa/mesa-26.3.1.tar.xz" | shasum -a 256 -c -
W="$work/mesa" OUT="$work/driver" bash gpu/venus/build-darwin.sh
bundle=$work/XnuCpuMetal.bundle
fw=$bundle/Contents/Frameworks
mkdir -p "$fw" "$bundle/Contents/MacOS" "$bundle/Contents/Resources/vulkan/icd.d"
cp "$plugin/Info.plist" "$bundle/Contents/"
cp xnu-m2v-bridge/target/x86_64-apple-darwin/release/libxnu_m2v.dylib "$fw/"
cp -L deps/lib/libvulkan.1.dylib "$fw/"
cp driver/lib/libvulkan_virtio.dylib "$fw/"
for lib in "$fw"/*.dylib; do
    chmod u+w "$lib"
    lipo "$lib" -verify_arch x86_64
    install_name_tool -id "@rpath/$(basename "$lib")" "$lib"
    codesign --force -s - "$lib"
done
for sub in '' vulkan/icd.d/; do
    if [[ -n $sub ]]; then rel=../../..; else rel=..; fi
    cat > "$bundle/Contents/Resources/${sub}virtio_icd.x86_64.json" <<EOF
{"file_format_version":"1.0.1","ICD":{"api_version":"1.4.0","library_arch":"64","library_path":"$rel/Frameworks/libvulkan_virtio.dylib"}}
EOF
done
xcrun clang++ -arch x86_64 -bundle -isysroot "$sdk" -F"$sdk/System/Library/PrivateFrameworks" \
    "$out/plugin.o" -L"$fw" -lxnu_m2v -Wl,-rpath,@loader_path/../Frameworks \
    -framework Foundation -framework Metal -framework IOKit -framework IOSurface \
    -framework IOGPU -o "$bundle/Contents/MacOS/XnuCpuMetal"
codesign --force -s - "$bundle"
codesign --verify --deep --strict "$bundle"
xcrun clang -arch x86_64 -fobjc-arc -Wall -Wextra -Werror -framework Foundation \
    "$repo/mac/load-graphics.m" -o "$work/load-graphics"
"$work/load-graphics" "$bundle"
echo "Intel bundle built in $bundle"
