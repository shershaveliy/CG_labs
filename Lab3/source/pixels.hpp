#pragma once
#include <cstdint> 
#include <vector>

struct Pixels {
    uint32_t width{};
    uint32_t height{};
    std::vector<uint8_t> rgba;
};
Pixels decodePng(const char* filename);
