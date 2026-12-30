#version 450
// Test quad of tests/test_soft_half_mac.cpp.
layout(push_constant) uniform Quad { vec4 rect; float depth; float kind; vec2 size; } quad;
void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(0, 1), vec2(1, 0), vec2(1, 1));
    const vec2 at = mix(quad.rect.xy, quad.rect.zw, corners[gl_VertexIndex]);
    gl_Position = vec4(at * 2.0 - 1.0, quad.depth, 1.0);
}
