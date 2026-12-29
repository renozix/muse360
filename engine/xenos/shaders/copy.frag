#version 450
layout(set = 1, binding = 0) uniform sampler2D s0;
layout(location = 0) in vec4 uv;
layout(location = 0) out vec4 o0;
void main() { o0 = texture(s0, uv.xy); }
