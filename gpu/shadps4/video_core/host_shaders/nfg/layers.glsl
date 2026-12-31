// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 Native FG: the scene with the game's tint and interface over it, from the layers their draws filled
// (vk_native_fg.cpp): x is linear, as the game blends. parts 1: the tint, drawn over black and over white; 2: the
// interface, premultiplied colour and what it lets through; 4: the world's words, told the same way, under the tint.
const float BareMost = 4.0; // the picture before tint and interface goes past white: a shade over it brings that back
vec3 srgb_code(vec3 x, float most) {
    x = clamp(x, 0.0, most);
    return mix(1.055 * pow(x, vec3(1.0 / 2.4)) - 0.055, 12.92 * x, lessThanEqual(x, vec3(0.0031308)));
}
vec3 srgb_code(vec3 x) { return srgb_code(x, 1.0); }
vec3 srgb_linear(vec3 s) {
    return mix(pow((s + 0.055) / 1.055, vec3(2.4)), s / 12.92, lessThanEqual(s, vec3(0.04045)));
}
vec3 under_layers(vec3 x, uint parts, vec3 black, vec3 white, vec4 over, vec4 world) {
    if ((parts & 4u) != 0u) x = x * world.a + world.rgb;
    if ((parts & 1u) != 0u) x = x * (white - black) + black;
    if ((parts & 2u) != 0u) x = x * over.a + over.rgb;
    return x;
}
