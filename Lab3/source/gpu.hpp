#pragma once
#include "graphics_internal.hpp"
#include <cstddef>

namespace gpu {
    struct Buffer {
        VkBuffer handle{};
        VmaAllocation allocation{};
        void* mapped{};
    };

    struct Image {
        VkImage handle{};
        VmaAllocation allocation{};
        VkImageView view{};
    };

    void check(VkResult result, const char* operation);
    void createBuffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host);
    void write(const Buffer& buffer, VkDeviceSize offset, const void* data, VkDeviceSize bytes);
    void destroy(Buffer& buffer);
    void createImage(Image& image, VkExtent2D extent, VkFormat format, VkImageUsageFlags use, VkImageAspectFlags aspect);
    void destroy(Image& image);
    VkShaderModule shader(const char* path);
    void viewport(VkCommandBuffer cmd, VkExtent2D extent);

    void transition(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
        VkImageLayout old_layout, VkImageLayout new_layout,
        VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage,
        VkAccessFlags src_access, VkAccessFlags dst_access);

    struct Upload {
        VkCommandPool pool{};
        VkCommandBuffer cmd{};
        VkFence fence{};
        Buffer staging[5]{};
        unsigned count{};
        Upload() = default;
        Upload(const Upload&) = delete;
        Upload& operator=(const Upload&) = delete;
        ~Upload();
        void begin();
        VkBuffer stage(const void* data, VkDeviceSize bytes);
        void geometry(Buffer& dst, const void* data, VkDeviceSize bytes, VkBufferUsageFlags use);
        void texture(Image& dst, const char* filename, VkFormat format);
        void finish();
    };
} // namespace gpu