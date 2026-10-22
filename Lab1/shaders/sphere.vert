#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 vertex_color;
layout(location = 0) out vec3 color;
layout(std140, row_major, set = 0, binding = 0) uniform Uniforms
{
    mat4 matrix;
    vec4 tint;
} u;

void main(){
    gl_Position = u.matrix * vec4(position, 1);
    color = vertex_color * u.tint.rgb;
}
