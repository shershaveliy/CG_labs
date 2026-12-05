#include "shadow.hpp"
#include <stdexcept>

namespace shadow {
    using graphics::internal::context;

    void Map::create() {
        // Нужны оба флага: писать глубину в проходе и читать её в основном шейдере.
        const VkImageUsageFlags use = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        const VkFormat candidates[]{ VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM };
        // Ищем первый формат, который GPU умеет и как depth attachment, и как sampled image.
        for (const VkFormat candidate : candidates) {
            VkFormatProperties props{};
            vkGetPhysicalDeviceFormatProperties(context.physical_device, candidate, &props);
            const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if ((props.optimalTilingFeatures & needed) != needed) continue;
            VkImageFormatProperties image_props{};
            const auto result = vkGetPhysicalDeviceImageFormatProperties(context.physical_device, candidate,
                VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, use, 0, &image_props);
            if (result != VK_SUCCESS || image_props.maxExtent.width < extent.width || image_props.maxExtent.height < extent.height) continue;
            format = candidate;
            break;
        }
        if (format == VK_FORMAT_UNDEFINED) throw std::runtime_error("No sampled depth format for the sun shadow map");
        gpu::createImage(image, extent, format, use, VK_IMAGE_ASPECT_DEPTH_BIT);

        // Сэмплер с аппаратным сравнением: шейдеру нужен sampler2DShadow.
        // Глубина вне карты = 1.0 (далеко), поэтому тени не появляются за границей.
        const VkSamplerCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .compareEnable = VK_TRUE,
            .compareOp = VK_COMPARE_OP_LESS, // fragment < stored → свет дошёл
            .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        };
        gpu::check(vkCreateSampler(context.device, &info, nullptr, &sampler), "create shadow comparison sampler");
    }

    void Map::begin(VkCommandBuffer cmd, const Settings& settings) {
        // Первый кадр карта пустая (UNDEFINED), дальше она уже была прочитана как sampled image.
        const bool ready = has_contents;
        gpu::transition(cmd, image.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
            ready ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            ready ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            ready ? VK_ACCESS_SHADER_READ_BIT : 0,
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

        // Динамический rendering без VkRenderPass: один depth-attachment, никакого цвета.
        const VkRenderingAttachmentInfo depth{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = image.view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,     // каждый кадр строим карту заново
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,   // результат прочтёт основной проход
            .clearValue = { .depthStencil = { 1.f, 0 } },
        };
        const VkRenderingInfo info{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea = { .extent = extent },
            .layerCount = 1,
            .colorAttachmentCount = 0,
            .pDepthAttachment = &depth,
        };
        vkCmdBeginRendering(cmd, &info);
        gpu::viewport(cmd, extent);
        // Сдвиг глубины уменьшает shadow acne; clamp=0, отдельная feature не требуется.
        vkCmdSetDepthBias(cmd, settings.bias_constant, 0.f, settings.bias_slope);
    }

    void Map::end(VkCommandBuffer cmd) {
        vkCmdEndRendering(cmd);
        // Меняем layout: проход записал глубину — фрагментный шейдер её теперь читает.
        gpu::transition(cmd, image.handle, VK_IMAGE_ASPECT_DEPTH_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        has_contents = true;
    }

    void Map::destroy() {
        if (sampler) vkDestroySampler(context.device, sampler, nullptr);
        gpu::destroy(image);
    }
} // namespace shadow