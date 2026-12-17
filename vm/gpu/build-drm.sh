#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Populate only the private Linux initramfs. The service uses the guest
# virtio render node. virglrenderer lives on QEMU's side.
set -euo pipefail
: "${ROOT:?}" "${GUEST_VENUS:?}"
stage=${1:?}
[[ -f $stage/linked && -d $stage/lib && -d $stage/run ]] || exit 2
lib=$ROOT/usr/lib/x86_64-linux-gnu
cc -std=gnu11 -O2 -static -Wall -Wextra -Werror -Ilinux -Ixnu -Iupstream/gpu/xnu-drm \
    vm/gpu/compare.c -o "$stage/compare"
cc -std=gnu11 -O2 -static -Wall -Werror -Wno-unused-parameter \
    upstream/gpu/xnu-drm/xnudrmd.c -o "$stage/xnudrmd"
cp vm/gpu/venus-fki "$stage/"
cp -L "$lib/libvulkan.so.1" "$GUEST_VENUS" "$stage/lib/"
printf '%s\n' '{"file_format_version":"1.0.0","ICD":{"library_path":"/lib/libvulkan_virtio.so","api_version":"1.3.0"}}' >"$stage/virtio.json"
cc -std=c11 -O2 -Wall -Wextra -Werror -I"$ROOT/usr/include" vm/gpu/raster.c \
    -L"$lib" -lvulkan -o "$stage/raster"
glslangValidator -V upstream/gpu/venus/test/compute.comp -o "$stage/compute.spv"
glslangValidator -V vm/gpu/cover.vert -o "$stage/cover.spv"
glslangValidator -V vm/gpu/check.frag -o "$stage/check.spv"
if [[ -n ${RX_METALLIB:-} ]]; then
    export RX_SPIRV=$stage/run/metal
    mkdir -m 700 "$RX_SPIRV"
    bash tools/translate-msl.sh
    mkdir -m 700 "$stage/translated"
    cp "$RX_SPIRV/"{words.spv,metal.vert.spv,metal.frag.spv,SHADERS} "$stage/translated/"
    glslangValidator -V vm/gpu/check_msl.frag -o "$stage/translated/verify.spv"
    spirv-val --target-env vulkan1.2 "$stage/translated/verify.spv"
    # The private profile and shader metadata are not guest inputs.
    # Keep them only in the temporary staging tree, outside the archive.
fi
ldd "$stage/raster" "$stage"/lib/libvulkan* | awk '$2=="=>" && $3 ~ /^\// {print $3}' | sort -u >"$stage/run/libs"
while read -r file; do cp -L "$file" "$stage/lib/"; done <"$stage/run/libs"
