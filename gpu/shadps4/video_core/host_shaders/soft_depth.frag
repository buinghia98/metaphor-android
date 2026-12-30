// SPDX-License-Identifier: GPL-2.0-or-later
// bbport BB_SOFT_HALF: the half (or quarter) size depth for the soft draws, and their target cleared to
// nothing drawn (colour 0, all of the picture kept). The nearest depth of each block: a soft draw behind a
// figure's outline is then left out of the whole block, never drawn over the figure; the background beside
// the outline takes its smoke from the neighbouring blocks in soft_up.frag.
#version 450
#extension GL_EXT_samplerless_texture_functions : require

layout(constant_id = 0) const int Factor = 2;
layout(set = 0, binding = 0) uniform texture2D full_depth;
layout(location = 0) out vec4 nothing;

void main() {
    const ivec2 limit = textureSize(full_depth, 0) - 1;
    const ivec2 first = ivec2(gl_FragCoord.xy) * Factor;
    float depth = 1.0;
    for (int y = 0; y < Factor; ++y) {
        for (int x = 0; x < Factor; ++x) {
            depth = min(depth, texelFetch(full_depth, min(first + ivec2(x, y), limit), 0).x);
        }
    }
    gl_FragDepth = depth;
    nothing = vec4(0.0, 0.0, 0.0, 1.0);
}
