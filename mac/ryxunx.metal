// SPDX-License-Identifier: GPL-2.0-or-later
// All three stages are ours. No shaders from an application or system library.
#include <metal_stdlib>
using namespace metal;

kernel void ryx_words(device const uint *a [[buffer(0)]],
                      device const uint *b [[buffer(1)]],
                      device uint *c [[buffer(2)]],
                      uint i [[thread_position_in_grid]]) {
    c[i] = (a[i] ^ (i * 37u)) + b[i];
}

vertex float4 ryx_vertex(uint i [[vertex_id]]) {
    return float4(i == 1 ? 3.0f : -1.0f, i == 2 ? 3.0f : -1.0f, 0.0f, 1.0f);
}

fragment float4 ryx_fragment(float4 p [[position]]) {
    return float4((uint(p.x) & 64u) ? 1.0f : 0.0f,
                  (uint(p.y) & 64u) ? 1.0f : 0.0f, 1.0f, 1.0f);
}
