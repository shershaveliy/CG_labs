#include "gpu.hpp"
#include "pixels.hpp"
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace gpu {
    using graphics::internal::context;

    void check(VkResult result, const char* operation) {
        if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + " (VkResult " + std::to_string(result) + ")");
    }

    void createBuffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host) {
        const VkBufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = bytes,
            .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        VmaAllocationCreateInfo memory{};
        memory.usage = host ? VMA_MEMORY_USAGE_AUTO : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (host) { // Для staging и UBO CPU будет писать напрямую
            memory.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        }
        else { // Для конечной геометрии просим память, локальную относительно GPU
            memory.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        }
        VmaAllocationInfo result{};
        check(vmaCreateBuffer(context.allocator, &info, &memory, &buffer.handle, &buffer.allocation, &result), "vmaCreateBuffer");
        buffer.mapped = result.pMappedData;
    }

    void write(const Buffer& buffer, VkDeviceSize offset, const void* data, VkDeviceSize bytes) {
        // Копируем данные CPU в отображённую память и делаем запись видимой GPU
        std::memcpy(static_cast<uint8_t*>(buffer.mapped) + offset, data, size_t(bytes));
        check(vmaFlushAllocation(context.allocator, buffer.allocation, offset, bytes), "vmaFlushAllocation");
    }

    void destroy(Buffer& buffer) {
        // Освобождаем буфер и сбрасываем состояние
        if (buffer.handle) vmaDestroyBuffer(context.allocator, buffer.handle, buffer.allocation);
        buffer = {};
    }

    void createImage(Image& image, VkExtent2D extent, VkFormat format, VkImageUsageFlags use, VkImageAspectFlags aspect) {
        // Создаём 2D-изображение с одним mip-уровнем и одним слоем
        const VkImageCreateInfo image_info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = format,
            .extent = { extent.width, extent.height, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = use,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        const VmaAllocationCreateInfo memory{
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
            .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        };
        check(vmaCreateImage(context.allocator, &image_info, &memory, &image.handle, &image.allocation, nullptr), "vmaCreateImage");
        const VkImageViewCreateInfo view{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = image.handle,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format,
            .subresourceRange = { aspect, 0, 1, 0, 1 },
        };
        // View задаёт интерпретацию изображения для выборки или записи
        check(vkCreateImageView(context.device, &view, nullptr, &image.view), "vkCreateImageView");
    }

    void destroy(Image& image) {
        // Сначала уничтожаем view, затем изображение и выделение
        if (image.view) vkDestroyImageView(context.device, image.view, nullptr);
        if (image.handle) vmaDestroyImage(context.allocator, image.handle, image.allocation);
        image = {};
    }

    VkShaderModule shader(const char* path) {
        // Загружаем готовый SPIR-V из файл
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) throw std::runtime_error(std::string("Shader not found: ") + path + " (run from project folder)");
        const std::streamsize bytes = file.tellg();
        if (bytes <= 0 || bytes % 4 != 0) throw std::runtime_error(std::string("Bad SPIR-V: ") + path);
        std::vector<uint32_t> code(size_t(bytes) / 4);
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(code.data()), bytes)) throw std::runtime_error(std::string("Cannot read ") + path);
        const VkShaderModuleCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = size_t(bytes),
            .pCode = code.data(),
        };
        VkShaderModule module{};
        check(vkCreateShaderModule(context.device, &info, nullptr, &module), "vkCreateShaderModule");
        return module;
    }

    void viewport(VkCommandBuffer cmd, VkExtent2D extent) {
        // Устанавливаем viewport и scissor на весь экран
        const VkViewport vp{ 0, 0, float(extent.width), float(extent.height), 0, 1 };
        const VkRect2D rect{ { 0, 0 }, extent };
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &rect);
    }

    void transition(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
        VkImageLayout old_layout, VkImageLayout new_layout,
        VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage,
        VkAccessFlags src_access, VkAccessFlags dst_access) {
        // Вставляет image barrier для смены layout и синхронизации доступа
        const VkImageMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = src_access,
            .dstAccessMask = dst_access,
            .oldLayout = old_layout,
            .newLayout = new_layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = { aspect, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    Upload::~Upload() {
        // Освобождаем временные ресурсы загрузки
        if (fence) vkDestroyFence(context.device, fence, nullptr);
        if (pool) vkDestroyCommandPool(context.device, pool, nullptr);
        for (Buffer& buffer : staging) destroy(buffer);
    }

    void Upload::begin() {
        // Создаём одноразовый командный буфер для загрузки
        const VkCommandPoolCreateInfo pool_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
            .queueFamilyIndex = context.graphics_queue_index,
        };
        check(vkCreateCommandPool(context.device, &pool_info, nullptr, &pool), "create upload command pool");
        const VkCommandBufferAllocateInfo alloc{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        check(vkAllocateCommandBuffers(context.device, &alloc, &cmd), "allocate upload command buffer");
        const VkCommandBufferBeginInfo begin_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        check(vkBeginCommandBuffer(cmd, &begin_info), "begin upload");
    }

    VkBuffer Upload::stage(const void* data, VkDeviceSize bytes) {
        // Копируем данные в staging-буфер, доступный CPU
        if (count == sizeof(staging) / sizeof(staging[0])) throw std::runtime_error("Too many staged resources");
        Buffer& buffer = staging[count++];
        createBuffer(buffer, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        write(buffer, 0, data, bytes);
        return buffer.handle;
    }

    void Upload::geometry(Buffer& dst, const void* data, VkDeviceSize bytes, VkBufferUsageFlags use) {
        // CPU -> staging -> DEVICE_LOCAL буфер, затем барьер для будущего чтения
        const VkBuffer src = stage(data, bytes);
        createBuffer(dst, bytes, use | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        const VkBufferCopy region{ .size = bytes };
        vkCmdCopyBuffer(cmd, src, dst.handle, 1, &region);
        const VkBufferMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = static_cast<VkAccessFlags>(
                use == VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
                    ? VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT
                    : VK_ACCESS_INDEX_READ_BIT),
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = dst.handle,
            .offset = 0,
            .size = bytes,
        };
        // После копирования разрешаем чтение вершин или индексов
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
    }

    void Upload::texture(Image& dst, const char* filename, VkFormat format) {
        // PNG -> staging -> VkImage с переводом в SHADER_READ_ONLY_OPTIMAL
        const Pixels pixels = decodePng(filename);
        const VkBuffer src = stage(pixels.rgba.data(), pixels.rgba.size());
        const VkExtent2D extent{ pixels.width, pixels.height };
        createImage(dst, extent, format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        // Готовим изображение к копированию
        transition(cmd, dst.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkBufferImageCopy copy{
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageExtent = { extent.width, extent.height, 1 },
        };
        vkCmdCopyBufferToImage(cmd, src, dst.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        // Переводим изображение в режим выборки шейдером
        transition(cmd, dst.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    }

    void Upload::finish() {
        // Завершаем запись, отправляем команды и ждём выполнения
        check(vkEndCommandBuffer(cmd), "end upload");
        const VkFenceCreateInfo fence_info{ .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        check(vkCreateFence(context.device, &fence_info, nullptr, &fence), "create upload fence");
        const VkSubmitInfo submit{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1,
            .pCommandBuffers = &cmd,
        };
        check(vkQueueSubmit(context.graphics_queue, 1, &submit, fence), "submit upload");
        // Ждём, пока GPU закончит копии
        check(vkWaitForFences(context.device, 1, &fence, VK_TRUE, UINT64_MAX), "wait for upload");
    }
} // namespace gpu