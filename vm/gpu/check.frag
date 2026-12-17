// SPDX-License-Identifier: GPL-2.0-only
#version 450
// One fragment for each element written by xnulinux's compute.comp.
// Discard every mismatch so that a precise occlusion query counts matches.
layout(std430, binding=0) readonly buffer Results { uint values[]; };
layout(push_constant) uniform Check { uint seed; uint flip; };
layout(location=0) out vec4 color;
void main() {
    uint i = uint(gl_FragCoord.y) * 2048u + uint(gl_FragCoord.x);
    uint expected = ((i ^ seed) * 2u + 1u) ^ uint(i == flip);
    if (values[i] != expected)
        discard;
    color = vec4(float(i & 255u) / 255.0, 0.5, 0.75, 1.0);
}
