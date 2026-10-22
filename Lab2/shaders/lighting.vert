#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec3 world_normal;

// Один uniform-буфер используется обоими шейдерами
layout(std140, row_major, set = 0, binding = 0) uniform Uniforms {
    mat4 view_projection;
    mat4 model;
    vec4 camera_position;
    vec4 light_to_source;
    vec4 light_color_intensity;
    vec4 ambient_color_intensity;
    vec4 albedo;
    vec4 specular_shininess;
} u;

void main() {
    vec4 world = u.model * vec4(position, 1.0);
    world_position = world.xyz;

    // Для единичной матрицы модели нормаль не меняется
    // Обратная транспонированная матрица также сохраняет её направление
    // относительно поверхности при неравномерном масштабе модели
    world_normal = transpose(inverse(mat3(u.model))) * normal;

    gl_Position = u.view_projection * world;
}
