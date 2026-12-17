#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Use the same pinned, patched compiler as the Metal plug-in. The Khronos
# profile and all generated input/output files stay inside the private lab.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
repo=$PWD
: "${RX_LAB:?}" "${RX_METALLIB:?}" "${RX_MSL_SHA:?}" "${VK_DRIVER_FILES:?}" "${RX_SPIRV:?}"
python3 tools/check_msl.py "$RX_METALLIB" "$RX_MSL_SHA"
export M2V=$RX_LAB/air-test
export CARGO_HOME=$M2V/cargo CARGO_BUILD_JOBS=${JOBS:-6}
export PATH=$M2V/rust/bin:$PATH
export METAL2VULKAN_REPRO_DIR=$RX_SPIRV/repro
[[ -d $RX_SPIRV && ! -L $RX_SPIRV && -f $M2V/gpu/revision && -x $M2V/rust/bin/cargo ]] ||
    { echo 'Run gpu-air-build first to prepare metal2vulkan.' >&2; exit 2; }
mkdir -p "$M2V/cli-build"
cd "$M2V/cli-build"
cat >Cargo.toml <<'TOML'
[package]
name="ryxunx-compile-air"
version="0.1.0"
edition="2024"
[[bin]]
name="metal2vulkan"
path="../gpu/xnu-cpu-metal/src/metal2vulkan/crates/metal2vulkan/src/main.rs"
[dependencies]
metal2vulkan={path="../gpu/xnu-cpu-metal/src/metal2vulkan/crates/metal2vulkan",features=["cli"]}
serde_json="1"
serde={version="1",features=["derive"]}
TOML
cp "$repo/vm/gpu/cli.lock" Cargo.lock
cargo build --release --locked
compiler=$PWD/target/release/metal2vulkan
cd "$RX_SPIRV"
vulkaninfo --json=0 >profile.log 2>&1
profiles=(VP_VULKANINFO_*890M*.json)
[[ ${#profiles[@]} == 1 && -s ${profiles[0]} ]]
common=(--profile "${profiles[0]}")
"$compiler" "$RX_METALLIB" words.spv "${common[@]}" --function ryx_words --emit-meta words.meta
"$compiler" "$RX_METALLIB" metal.spv "${common[@]}" --function ryx_vertex --fragment ryx_fragment \
    --color-format 0:BGRA8Unorm --emit-meta metal.meta
python3 "$repo/tools/check_msl.py" "$RX_METALLIB" "$RX_MSL_SHA"
python3 - <<'PY'
from pathlib import Path
import json
kernel=json.loads(Path("words.meta").read_bytes())
render=json.loads(Path("metal.meta").read_bytes())
layout=kernel["layout"]
def check(ok):
    if not ok: raise SystemExit("Unsupported Metal pipeline interface")
check(layout["push_constants"]==[{"offset":0,"size":44,"stages":32}])
check(len(layout["sets"])==1 and layout["sets"][0]["set"]==0)
args=layout["sets"][0]["bindings"]
check(len(args)==3 and all((a["ty"],a["count"],a["stages"],a["binding"])==(7,1,32,i)
    and a["source"]["Buffer"]["index"]==i for i,a in enumerate(args)))
check(len(kernel["stages"])==1 and kernel["stages"][0]["stage"]=="comp")
spec=kernel["stages"][0]["specialization"]["constants"]
check([(v["id"],v["size"],v["key"]) for v in spec]==
      [(0,4,{"LocalSize":"X"}),(1,4,{"LocalSize":"Y"}),(2,4,{"LocalSize":"Z"}),(3,4,"MultiRegion")])
check(not render["layout"]["push_constants"])
check(all(s["set"]==0 and not s["bindings"] and not s["flags"] for s in render["layout"]["sets"]))
check(sorted(stage["stage"] for stage in render["stages"])==["frag","vert"])
check(all(s["entry_point"]=="main" for s in kernel["stages"]+render["stages"]))
PY
for shader in words.spv metal.vert.spv metal.frag.spv; do
    spirv-val --target-env vulkan1.2 "$shader"
done
sha256sum words.spv metal.vert.spv metal.frag.spv >SHADERS
echo 'RX PASS metallib compute, vertex and BGRA8 fragment translated and validated'
