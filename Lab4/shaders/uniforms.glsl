// Общие UBO-объявления для всех шейдеров; порядок полей совпадает с C++
// std140 задаёт выравнивание, row_major — что C++ хранит строки матрицы подряд
layout(std140, row_major, set = 0, binding = 0) uniform SceneBlock {
    mat4 view_projection; // P*V экранной камеры
    vec4 eye; // Позиция камеры (нужна для блика)
    vec4 sun_dir; // XYZ — направление от поверхности к солнцу

    vec4 sun_rgb; // RGB солнца уже умножены на интенсивность.
    vec4 ambient; // RGB равномерной подсветки.
    mat4 sun_view_projection;
} scene_data;

// Одна запись на объект; нужную выбирает динамическое смещение в vkCmdBindDescriptorSets
layout(std140, row_major, set = 1, binding = 0) uniform ModelBlock {
    mat4 model; // M: из координат сетки в мировые
    vec4 albedo_tint; // Множитель цвета текстуры
    vec4 specular_shininess; // RGB блика; W — показатель степени
} model_data;
