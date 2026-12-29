#version 450
layout(set = 0, binding = 0, std140) uniform C { vec4 c[8]; };
layout(location = 0) in vec4 position;
layout(location = 1) in vec4 uv;
layout(location = 0) out vec4 o_uv;
void main()
{
	vec4 w = c[0] * position.x + c[1] * position.y + c[2] * position.z + c[3];
	gl_Position = c[4] * w.x + c[5] * w.y + c[6] * w.z + c[7] * w.w;
	o_uv = vec4(uv.xy, 0.0, 0.0);
}
