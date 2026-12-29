#version 450
layout(set = 0, binding = 0, std140) uniform C { vec4 c[1]; };
layout(location = 0) out vec4 o0;
void main() { o0 = c[0]; }
