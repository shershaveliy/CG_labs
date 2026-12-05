#version 450
#extension GL_GOOGLE_include_directive : require
#include "uniforms.glsl"

layout(push_constant) uniform DrawPush {
    float time;
    uint animated;
} push_data;

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec3 world_normal;
layout(location = 2) in vec2 texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 1, binding = 1) uniform sampler2D albedo_map;
layout(set = 0, binding = 1) uniform sampler2DShadow sun_shadow;

// Безопасная нормализация: не делим на ноль, если длина ~0.
vec3 unit(vec3 v) {
    return v * inversesqrt(max(dot(v,v), 1e-8));
}

// Вклад одного источника по модели Блинна-Фонга: диффуз + блик, без ambient.
vec3 blinnPhong(vec3 base, vec3 N, vec3 V, vec3 L, vec3 light_rgb) {
    float diffuse = max(dot(N, L), 0.0);
    vec3 H = unit(L + V);
    float shine = model_data.specular_shininess.w;
    float specular = diffuse > 0.0 ? pow(max(dot(N, H), 0.0), shine) : 0.0;
    return light_rgb * (base * diffuse + model_data.specular_shininess.rgb * specular);

}

float sunVisibility(vec3 point) {
    vec4 clip = scene_data.sun_view_projection * vec4(point, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    if (any(greaterThan(abs(ndc.xy), vec2(1.0))) || ndc.z < 0.0 || ndc.z > 1.0) return 1.0;
    vec2 uv = ndc.xy * .5 + .5;
    float reference = ndc.z - .00055;
    return textureLod(sun_shadow, vec3(uv, reference), 0.0);
}

void main() {
    vec3 base;
    if (push_data.animated != 0u) {
        // Анимированный режим: две выборки одной карты по разным UV и подкраска.
        float t = push_data.time;
        vec2 uv1 = texcoord + vec2(.07*t, .04*sin(t));
        vec2 uv2 = texcoord * 2.0 + vec2(-.12*t, .09*t);
        vec3 first = texture(albedo_map, uv1).rgb;
        vec3 second = texture(albedo_map, uv2).rgb;
        float wave = .5 + .5*sin(2.0*t + 6.283185*texcoord.y);
        vec3 modulation = mix(vec3(.78,.92,1), vec3(1,.70,.52), wave);
        base = mix(first, second, .18 + .52*wave) * modulation;
    } else {
        base = texture(albedo_map, texcoord).rgb;
    }
    base *= model_data.albedo_tint.rgb;
    vec3 N = unit(world_normal);
    vec3 V = unit(scene_data.eye.xyz - world_position);
    vec3 sun = scene_data.sun_dir.xyz;
    vec3 color = base * scene_data.ambient.rgb;
    float visible = scene_data.sun_dir.w != 0.0 ? sunVisibility(world_position) : 1.0;
    color += visible * blinnPhong(base, N, V, sun, scene_data.sun_rgb.rgb);
    out_color = vec4(color, 1.0);
}
