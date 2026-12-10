#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec4 bgra;
layout(location=0) out vec4 color;
layout(push_constant) uniform View { vec2 scale; } view;
void main() {
    gl_Position = vec4(position.xy * view.scale - 1.0, position.z, 1.0);
    gl_PointSize = 1.0;
    color = bgra.bgra;
}
