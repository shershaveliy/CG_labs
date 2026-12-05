// Вершинный шейдер прохода глубины для карты теней: только позиция, без цвета и фрагментного шейдера
#version 450
#extension GL_GOOGLE_include_directive : require
#include "uniforms.glsl"

layout(location = 0) in vec3 position; // Здесь читаем только координаты, нормали и UV не нужны

void main() {
    // Переводим вершину в мир той же моделью, что и в основном проходе
    vec4 world = model_data.model * vec4(position, 1.0);
    // Матрица света выдаёт clip-позицию; растеризатор сам делит на w и сохраняет ближайшую глубину
    gl_Position = scene_data.sun_view_projection * world;
}