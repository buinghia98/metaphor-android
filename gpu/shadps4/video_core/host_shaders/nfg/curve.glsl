// SPDX-License-Identifier: GPL-2.0-or-later
// PORT-PAD3 Native FG: what the screen shows of the game's linear picture. The brightness pass writes pow(colour, c)
// into an sRGB target, so the 8-bit value is the sRGB code of that. One function for snap.comp and compose.comp: the
// two results are compared to the bit.
vec3 display_code(vec3 l, float c) {
    precise vec3 x = pow(clamp(l, 0.0, 1.0), vec3(c));
    precise vec3 s = mix(1.055 * pow(x, vec3(1.0 / 2.4)) - 0.055, 12.92 * x, lessThanEqual(x, vec3(0.0031308)));
    return floor(s * 255.0 + 0.5) / 255.0;
}
float display_linear(float s) { return s <= 0.04045 ? s / 12.92 : pow((s + 0.055) / 1.055, 2.4); }
