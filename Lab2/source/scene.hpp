#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace scene {
constexpr float pi = 3.14159265359f;
struct Vertex { float position[3]; float normal[3]; };
struct Mesh { std::vector<Vertex> vertices; std::vector<uint32_t> indices; };

inline void triangle(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c) {
    mesh.indices.push_back(a);
    mesh.indices.push_back(b);
    mesh.indices.push_back(c);
}

inline Mesh sphere() {
    Mesh mesh;
    mesh.vertices.push_back({{0, 1, 0}, {}}); // Северный полюс
    for (int ring = 1; ring <= 7; ++ring) {
        float theta = pi * ring / 8;
        for (int sector = 0; sector < 14; ++sector) {
            float phi = 2 * pi * sector / 14;
            mesh.vertices.push_back({{std::sin(theta) * std::cos(phi),
                std::cos(theta), std::sin(theta) * std::sin(phi)}, {}});
        }
    }
    mesh.vertices.push_back({{0, -1, 0}, {}});

    for (Vertex& vertex : mesh.vertices)
        for (int i = 0; i < 3; ++i)
            vertex.normal[i] = vertex.position[i];

    for (uint32_t s = 0; s < 14; ++s) {
        uint32_t next = (s + 1) % 14;
        triangle(mesh, 0, 1 + next, 1 + s);
        for (uint32_t ring = 0; ring < 6; ++ring) {
            uint32_t a = 1 + ring * 14 + s;
            uint32_t b = 1 + ring * 14 + next;
            triangle(mesh, a, b, a + 14); 
            triangle(mesh, b, b + 14, a + 14);
        }
        triangle(mesh, 99, 85 + s, 85 + next);
    }
    return mesh;
}


struct Matrix { float a[4][4]{}; };
inline Matrix operator*(const Matrix& left, const Matrix& right) {
    Matrix result;
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
            for (int k = 0; k < 4; ++k)
                result.a[row][column] += left.a[row][k] * right.a[k][column];
    return result;
}
inline Matrix translation(float x, float y, float z) {
    return {{{1,0,0,x}, {0,1,0,y}, {0,0,1,z}, {0,0,0,1}}};
}
inline Matrix scale(float x, float y, float z) {
    return {{{x,0,0,0}, {0,y,0,0}, {0,0,z,0}, {0,0,0,1}}};
}
inline Matrix rotateX(float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return {{{1,0,0,0}, {0,c,-s,0}, {0,s,c,0}, {0,0,0,1}}};
}
inline Matrix rotateY(float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return {{{c,0,s,0}, {0,1,0,0}, {-s,0,c,0}, {0,0,0,1}}};
}
inline Matrix rotateZ(float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return {{{c,-s,0,0}, {s,c,0,0}, {0,0,1,0}, {0,0,0,1}}};
}
inline Matrix perspective(float aspect, float fov) {
    float n = 0.1f, f = 100, k = 1 / std::tan(fov / 2);
    return {{{k/aspect,0,0,0}, {0,-k,0,0}, {0,0,f/(f-n),-f*n/(f-n)}, {0,0,1,0}}};
}
// Камера в мире: T(position) * RY(yaw) * RX(-pitch) * RZ(roll)
inline Matrix cameraView(const float position[3], float yaw, float pitch, float roll) {
    return rotateZ(-roll) * rotateX(pitch) * rotateY(-yaw)
        * translation(-position[0], -position[1], -position[2]);
}
// Камера смотрит в +Z
}
