// SPDX-License-Identifier: GPL-2.0-or-later
#version 450
// Verify the translated compute kernel and color output with an independent
// stage and precise occlusion counts. BGRA8 words have the blue byte first.
layout(std430, binding=2) readonly buffer Results { uint values[]; };
layout(std430, binding=3) readonly buffer Readback { uint pixels[]; };
layout(push_constant) uniform Check { uint seed; uint flip; uint plane; };
layout(location=0) out vec4 color;
void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    uint i = p.y * 2560u + p.x;
    uint left = i ^ seed;
    uint right = 0xaadc0001u - i;
    uint word = (left ^ (37u * i)) + right;
    uint pixel = 0xff0000ffu | (uint((p.x & 64u) != 0u) * 0x00ff0000u)
                             | (uint((p.y & 64u) != 0u) * 0x0000ff00u);
    uint expected = (plane == 0u ? word : pixel) ^ uint(i == flip);
    if ((plane == 0u ? values[i] : pixels[i]) != expected)
        discard;
    color = vec4(0.25,0.5,0.75,1.0);
}
