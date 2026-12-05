#pragma once
#include "gpu.hpp"

namespace shadow {
    constexpr VkExtent2D extent{ 1024, 1024 };

    struct Settings {
        bool enabled = true;
        float half_extent = 5.5f;
        float bias_constant = 1.25f;
        float bias_slope = 1.6f;
    };

    struct Map {
        gpu::Image image{};
        bool has_contents{};
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkSampler sampler{};
        void create();
        void begin(VkCommandBuffer cmd, const Settings& settings);
        void end(VkCommandBuffer cmd);
        void destroy();
    };
} // namespace shadow