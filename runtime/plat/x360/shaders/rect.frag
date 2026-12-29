#version 450
// Color liso interpolado; la mezcla por alfa la hace el estado de la GPU.
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 o_color;

void main()
{
	o_color = v_color;
}
