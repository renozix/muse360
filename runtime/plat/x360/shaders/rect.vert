#version 450
// Esquina de un rectángulo de color liso: posición en espacio de recorte y color.
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 0) out vec4 v_color;

void main()
{
	gl_Position = vec4(a_position, 0.0, 1.0);
	v_color = a_color;
}
