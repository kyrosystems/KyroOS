#version 450
layout(location=0) in vec4 color;
layout(location=0) out vec4 pixel;
layout(constant_id=0) const bool gradient = false;
layout(push_constant) uniform Steps { layout(offset=8) uint dx; uint dy; } steps;
uvec3 channels(uint c) { return (uvec3(c) >> uvec3(16, 8, 0)) & 255u; }
void main() {
    pixel = color;
    if (gradient) {
        uvec3 rgb = uvec3(round(color.rgb * 255.0)) +
            uint(gl_FragCoord.x) * channels(steps.dx) + uint(gl_FragCoord.y) * channels(steps.dy);
        pixel.rgb = vec3(rgb & 255u) / 255.0;
    }
}
