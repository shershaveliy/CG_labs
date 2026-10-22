#version 450

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec3 world_normal;
layout(location = 0) out vec4 out_color;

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
    // N — наружная нормаль. после интерполяции возвращаем длину 1
    vec3 N = normalize(world_normal);
    // L — направление от поверхности к источнику; у всех фрагментов одно
    vec3 L = u.light_to_source.xyz;
    vec3 to_camera = u.camera_position.xyz - world_position;

    float diffuse = max(dot(N, L), 0.0);
    float specular = 0.0;

    // Блик считаем только на освещённой стороне
    // Проверки защищают от деления на ноль при нормализации
    if (diffuse > 0.0 && dot(to_camera, to_camera) > 1e-8) {
        vec3 V = normalize(to_camera);
        vec3 halfway = L + V;
        if (dot(halfway, halfway) > 1e-8) {
            vec3 H = normalize(halfway);
            specular = pow(max(dot(N, H), 0.0), u.specular_shininess.w);
        }
    }

    vec3 ambient = u.albedo.rgb * u.ambient_color_intensity.rgb
                 * u.ambient_color_intensity.w;
    vec3 direct_light = u.light_color_intensity.rgb * u.light_color_intensity.w;
    vec3 color = ambient + direct_light *
        (u.albedo.rgb * diffuse + u.specular_shininess.rgb * specular);

    out_color = vec4(color, 1.0);
}
