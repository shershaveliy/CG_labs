#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace scene {
    constexpr float pi = 3.14159265359f;
    constexpr float rad = pi / 180.f;

    struct Vertex {
        float position[3];
        float normal[3];
        float uv[2];
    };

    struct Mesh {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
    };

    inline void triangle(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c) {
        mesh.indices.push_back(a);
        mesh.indices.push_back(b);
        mesh.indices.push_back(c);
    }

    inline Mesh sphere() {
        constexpr uint32_t sectors = 32;
        constexpr uint32_t stacks = 16;
        constexpr uint32_t row = sectors + 1;
        Mesh mesh;
        for (uint32_t j = 1; j < stacks; ++j) {
            const float v = float(j) / stacks;
            const float theta = pi * v;
            const float y = std::cos(theta);
            const float radius = std::sin(theta);
            for (uint32_t i = 0; i <= sectors; ++i) {
                const float u = float(i) / sectors;
                const float phi = i == sectors ? 0.f : 2.f * pi * u;
                const float x = radius * std::cos(phi);
                const float z = radius * std::sin(phi);
                mesh.vertices.push_back({ { x, y, z },{ x, y, z },{ u, v } });
            }
        }
        for (uint32_t i = 0; i < sectors; ++i) {
            const float u = (float(i) + .5f) / sectors;
            const uint32_t north = uint32_t(mesh.vertices.size());
            mesh.vertices.push_back({ { 0, 1, 0 },{ 0, 1, 0 },{ u, 0 } });
            const uint32_t south = uint32_t(mesh.vertices.size());
            mesh.vertices.push_back({ { 0, -1, 0 },{ 0, -1, 0 },{ u, 1 } });
            triangle(mesh, north, i + 1, i);
            for (uint32_t j = 0; j < stacks - 2; ++j) {
                const uint32_t a = j * row + i;
                const uint32_t b = a + 1;
                triangle(mesh, a, b, a + row);
                triangle(mesh, b, b + row, a + row);
            }
            const uint32_t last = (stacks - 2) * row + i;
            triangle(mesh, south, last, last + 1);
        }
        return mesh;
    }

    inline Mesh floorMesh() {
        return {
            {
                { { -5, -1, -3 },{ 0, 1, 0 },{ 0, 0 } },
                { { -5, -1,  5 },{ 0, 1, 0 },{ 0, 4 } },
                { { 5, -1,  5 },{ 0, 1, 0 },{ 5, 4 } },
                { { 5, -1, -3 },{ 0, 1, 0 },{ 5, 0 } },
            },
            { 0, 1, 2, 0, 2, 3 },
        };
    }

    struct Vec3 { float x, y, z; };
    inline Vec3 operator+(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline Vec3 operator-(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline Vec3 operator*(Vec3 a, float b) { return { a.x * b, a.y * b, a.z * b }; }
    inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline Vec3 cross(Vec3 a, Vec3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    inline Vec3 normalized(Vec3 v, Vec3 fallback = { 0, 0, 1 }) {
        const float d2 = dot(v, v);
        return d2 > 1e-8f ? v * (1.f / std::sqrt(d2)) : fallback;
    }

    inline Vec3 sunDirection(float azimuth, float elevation) {
        azimuth *= rad;
        elevation *= rad;
        const float h = std::cos(elevation);
        return { h * std::sin(azimuth), std::sin(elevation), h * std::cos(azimuth) };
    }

    struct Matrix { float a[4][4]{}; };
    inline Matrix operator*(const Matrix& l, const Matrix& r) {
        Matrix out{};
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                for (int k = 0; k < 4; ++k)
                    out.a[i][j] += l.a[i][k] * r.a[k][j];
        return out;
    }
    inline Matrix translation(float x, float y, float z) { return { { { 1,0,0,x },{ 0,1,0,y },{ 0,0,1,z },{ 0,0,0,1 } } }; }
    inline Matrix scale(float k) { return { { { k,0,0,0 },{ 0,k,0,0 },{ 0,0,k,0 },{ 0,0,0,1 } } }; }
    inline Matrix rotateX(float angle) {
        const float c = std::cos(angle), s = std::sin(angle);
        return { { { 1,0,0,0 },{ 0,c,-s,0 },{ 0,s,c,0 },{ 0,0,0,1 } } };
    }
    inline Matrix rotateY(float angle) {
        const float c = std::cos(angle), s = std::sin(angle);
        return { { { c,0,s,0 },{ 0,1,0,0 },{ -s,0,c,0 },{ 0,0,0,1 } } };
    }
    inline Matrix rotateZ(float angle) {
        const float c = std::cos(angle), s = std::sin(angle);
        return { { { c,-s,0,0 },{ s,c,0,0 },{ 0,0,1,0 },{ 0,0,0,1 } } };
    }
    inline Matrix cameraView(const float p[3], const float angles[3]) {
        return rotateZ(-angles[2] * rad) * rotateX(angles[1] * rad) * rotateY(-angles[0] * rad)
            * translation(-p[0], -p[1], -p[2]);
    }
    inline Matrix perspective(float aspect, float fov, float n = .1f, float f = 100.f) {
        const float k = 1.f / std::tan(fov * .5f);
        return { { { k / aspect,0,0,0 },{ 0,-k,0,0 },{ 0,0,f / (f - n),-n * f / (f - n) },{ 0,0,1,0 } } };
    }

    inline Matrix lookAt(Vec3 eye, Vec3 target) {
        // Строим ортонормированный базис «камеры света»
        const Vec3 forward = normalized(target - eye); // ось +Z смотрит от света к цели
        const Vec3 up_hint = std::abs(forward.y) > .99f ? Vec3{ 0, 0, 1 } : Vec3{ 0, 1, 0 }; // другой ориентир, если взгляд почти вертикальный
        const Vec3 right = normalized(cross(up_hint, forward));
        const Vec3 up = cross(forward, right); // восстанавливаем перпендикулярный верх
        // Матрица переводит точку p в координаты света
        return { { { right.x, right.y, right.z, -dot(right, eye) },
                 { up.x, up.y, up.z, -dot(up, eye) },
                 { forward.x, forward.y, forward.z, -dot(forward, eye) },
                 { 0, 0, 0, 1 } } };
    }

    inline Matrix orthographic(float half_extent, float n, float f) {
      
        return { { { 1.f / half_extent, 0, 0, 0 }, 
                 { 0, -1.f / half_extent, 0, 0 },
                 { 0, 0, 1.f / (f - n), -n / (f - n) },
                 { 0, 0, 0, 1 } } };
    }
}
