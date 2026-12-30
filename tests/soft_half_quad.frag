#version 450
// Test quad of tests/test_soft_half_mac.cpp: the same picture at any size of the target.
layout(push_constant) uniform Quad { vec4 rect; float depth; float kind; vec2 size; } quad;
layout(location = 0) out vec4 color;
void main() {
    const vec2 uv = gl_FragCoord.xy / quad.size;
    if (quad.kind < 0.5) {
        color = vec4(0.1, 0.2 + 0.3 * uv.x, 0.4, 0.8);
    } else if (quad.kind < 1.5) {
        color = vec4(0.9, 0.7, 0.2, 0.6);
    } else if (quad.kind < 2.5) {
        color = vec4(0.8, 0.8, 0.85, 0.3 + 0.4 * uv.x);
    } else if (quad.kind < 3.5) {
        color = vec4(0.4, 0.35, 0.3, 0.2 + 0.3 * uv.y);
    } else {
        color = vec4(0.3, 0.1, 0.0, 0.5 * uv.y);
    }
}
