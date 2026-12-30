// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SOFT_HALF: the soft draws' half-size target over the full picture (blended One, SrcAlpha: the
// colour is premultiplied, alpha is what the picture keeps). Of the four half texels around a pixel, those
// whose depth is this pixel's count: bilinear weights divided by the relative distance apart (1 - depth is
// about 1 / distance), so smoke does not cross a figure's outline either way.
#version 450
#extension GL_EXT_samplerless_texture_functions : require

layout(constant_id = 0) const int Factor = 2;
layout(set = 0, binding = 0) uniform texture2D half_color;
layout(set = 0, binding = 1) uniform texture2D half_depth;
layout(set = 0, binding = 2) uniform texture2D full_depth;
layout(location = 0) out vec4 color;

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec2 at = gl_FragCoord.xy / float(Factor) - 0.5;
    const ivec2 first = ivec2(floor(at));
    const vec2 part = at - vec2(first);
    const ivec2 limit = textureSize(half_color, 0) - 1;
    const float here = max(1.0 - texelFetch(full_depth, pixel, 0).x, 1e-7);
    vec4 sum = vec4(0.0);
    float total = 0.0, closest = 1.0;
    bool drawn = false;
    // The four around the pixel; where none of them is this pixel's depth (beside an outline, its blocks
    // all took the figure's: soft_depth.frag), the sixteen around it, which reach past the figure.
    for (int ring = 0; ring < 2 && (ring == 0 || closest > 0.2); ++ring) {
        sum = vec4(0.0);
        total = 0.0;
        for (int y = -ring; y < 2 + ring; ++y) {
            for (int x = -ring; x < 2 + ring; ++x) {
                const ivec2 texel = clamp(first + ivec2(x, y), ivec2(0), limit);
                const vec4 value = texelFetch(half_color, texel, 0);
                drawn = drawn || value != vec4(0.0, 0.0, 0.0, 1.0);
                const float there = max(1.0 - texelFetch(half_depth, texel, 0).x, 1e-7);
                const float apart = abs(there - here) / max(there, here);
                closest = min(closest, apart);
                const vec2 away = max(vec2(1.0) - abs(vec2(x, y) - part), 0.0);
                const float weight = (away.x * away.y + 1e-3) / (1e-3 + apart * apart * 100.0 + apart);
                sum += weight * value;
                total += weight;
            }
        }
    }
    if (!drawn) {
        discard;
    }
    color = sum / total;
}
