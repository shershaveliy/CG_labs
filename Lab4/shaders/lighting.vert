#version 450
#extension GL_GOOGLE_include_directive : require
#include "uniforms.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec3 world_normal;
layout(location = 2) out vec2 texcoord;

void main() {
    // Переводим вершину в мировые координаты (w=1 — это точка).
    vec4 world = model_data.model * vec4(position, 1.0);
    world_position = world.xyz;
    // Обратная транспонированная mat3 нужна, чтобы нормаль осталась перпендикулярной при неравномерном масштабе.
    world_normal = transpose(inverse(mat3(model_data.model))) * normal;
    texcoord = uv;
    // Итоговая clip-позиция: P*V*M. Деление на w и растеризация — дальше.
    gl_Position = scene_data.view_projection * world;
}