#include "application.hpp"
#include "scene.hpp"
#include <imgui.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <cstring>
#include <cstddef>

namespace application {
namespace {
using namespace scene;
struct Buffer { VkBuffer handle{}; VmaAllocation allocation{}; void* memory{}; };

struct alignas(16) Uniforms {
    Matrix view_projection;            //P * V: мировая точка в clip-координаты
    Matrix model;                      // M: вершина сферы в мировая точка
    float camera_position[4];          // XYZ — положение камеры, W не используется
    float light_to_source[4];          // XYZ — единичное направление К свету
    float light_color_intensity[4];    // RGB — цвет направленного света, W — сила
    float ambient_color_intensity[4];  //RGB — цвет фона, W — сила
    float albedo[4];                   // RGB — основной цвет материала
    float specular_shininess[4];       // RGB — цвет блика, W — степень блеска
};
static_assert(sizeof(Uniforms) == 224
    && offsetof(Uniforms, camera_position) == 128
    && offsetof(Uniforms, specular_shininess) == 208);

struct Settings {
    float camera[3] = {0, 0, -3.5f};
    float rotation[3] = {0, 0, 0};
    float fov = 52;
    float light_yaw = -145, light_pitch = 35;
    float light_color[3] = {1, 0.95f, 0.85f};
    float light_intensity = 0.85f;
    float ambient_color[3] = {1, 1, 1};
    float ambient_intensity = 0.15f;
    float albedo[3] = {0.25f, 0.52f, 0.76f};
    float specular[3] = {1, 1, 1};
    float shininess = 32;
};
Settings settings;
Buffer vertices, indices, uniform;
uint32_t index_count = 0;
VkDescriptorSet descriptor{};
VkDescriptorSetLayout descriptor_layout{};
VkDescriptorPool descriptor_pool{};
VkPipelineLayout pipeline_layout{};
VkPipeline pipeline{};
VkShaderModule shaders[2]{};

void check(VkResult result) {
    if (result != VK_SUCCESS) throw std::runtime_error("Vulkan operation failed: " + std::to_string(result));
}
void createBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage) {
    const VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    const VmaAllocationCreateInfo allocation = {
        .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO};
    VmaAllocationInfo mapped{};
    check(vmaCreateBuffer(graphics::internal::context.allocator, &info, &allocation,
        &buffer.handle, &buffer.allocation, &mapped));
    buffer.memory = mapped.pMappedData;
}

void writeBuffer(Buffer& buffer, const void* data, size_t size){
    std::memcpy(buffer.memory, data, size);
    check(vmaFlushAllocation(graphics::internal::context.allocator, buffer.allocation, 0, size));
}

void destroyBuffer(Buffer& buffer){
    if (buffer.handle) vmaDestroyBuffer(graphics::internal::context.allocator, buffer.handle, buffer.allocation);
    buffer = {};
}

VkShaderModule loadShader(const char* filename){
    std::ifstream file(filename, std::ios::binary | std::ios::ate);
    
    if (!file) throw std::runtime_error("Shader not found: compile shaders and run from project root");
    
    std::streamsize size = file.tellg();
    
    if (size <= 0 || size % 4 != 0) throw std::runtime_error("Invalid SPIR-V file");
    
    std::vector<uint32_t> code(static_cast<size_t>(size) / 4);
    file.seekg(0);

    if (!file.read(reinterpret_cast<char*>(code.data()), size)) throw std::runtime_error("Cannot read shader");
    const VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = static_cast<size_t>(size), .pCode = code.data()};
    
    VkShaderModule module{};
    check(vkCreateShaderModule(graphics::internal::context.device, &info, nullptr, &module));
    return module;
}

void createDescriptor(){
    auto& context = graphics::internal::context;
    const VkDescriptorSetLayoutBinding binding = {.binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT};
    
    const VkDescriptorSetLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &binding};
    
    check(vkCreateDescriptorSetLayout(context.device, &layout, nullptr, &descriptor_layout));
    
    const VkDescriptorPoolSize capacity = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
    const VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &capacity};
    
    check(vkCreateDescriptorPool(context.device, &pool, nullptr, &descriptor_pool));
    createBuffer(uniform, sizeof(Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    
    const VkDescriptorSetAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptor_pool, .descriptorSetCount = 1, .pSetLayouts = &descriptor_layout};
    check(vkAllocateDescriptorSets(context.device, &allocation, &descriptor));
    
    const VkDescriptorBufferInfo buffer = {uniform.handle, 0, sizeof(Uniforms)};
    const VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = descriptor, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &buffer};
    vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);

    const VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &descriptor_layout};
    check(vkCreatePipelineLayout(context.device, &layout_info, nullptr, &pipeline_layout));
}
void createPipeline(){
    auto& context = graphics::internal::context;
    shaders[0] = loadShader("shaders/lighting.vert.spv");
    shaders[1] = loadShader("shaders/lighting.frag.spv");

    const VkPipelineShaderStageCreateInfo stages[] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = shaders[0], .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = shaders[1], .pName = "main"}};
    
    const VkVertexInputBindingDescription binding = {0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    
    const VkVertexInputAttributeDescription attributes[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)}};
    
    const VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = attributes};
    
    const VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    
    const VkPipelineViewportStateCreateInfo viewport = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1};
    
    const VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    
    const VkPipelineMultisampleStateCreateInfo samples = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    
    const VkPipelineDepthStencilStateCreateInfo depth = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
    
    const VkPipelineColorBlendAttachmentState attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
    
    const VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &attachment};
    
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    
    const VkPipelineDynamicStateCreateInfo dynamic = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = states};
    const VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly,
        .pViewportState = &viewport, .pRasterizationState = &rasterization, .pMultisampleState = &samples,
        .pDepthStencilState = &depth, .pColorBlendState = &blend, .pDynamicState = &dynamic,
        .layout = pipeline_layout, .renderPass = context.render_pass};
    check(vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
}
Uniforms makeUniforms() {
    const auto extent = graphics::internal::context.swapchain_extent;
    const float aspect = static_cast<float>(extent.width) / extent.height;
    const auto& s = settings;
    constexpr float radians = pi / 180.0f;

    const Matrix view = cameraView(s.camera, s.rotation[0] * radians,
                                  s.rotation[1] * radians, s.rotation[2] * radians);
    const float azimuth = s.light_yaw * radians;
    const float elevation = s.light_pitch * radians;
    const float horizontal = std::cos(elevation);

    return {
        perspective(aspect, s.fov * radians) * view,
        scale(1, 1, 1), // Сфера в начале координат, радиус 1
        {s.camera[0], s.camera[1], s.camera[2], 0},
        {horizontal * std::sin(azimuth), std::sin(elevation),
         horizontal * std::cos(azimuth), 0}, // Единичное направление к источнику
        {s.light_color[0], s.light_color[1], s.light_color[2], s.light_intensity},
        {s.ambient_color[0], s.ambient_color[1], s.ambient_color[2], s.ambient_intensity},
        {s.albedo[0], s.albedo[1], s.albedo[2], 1},
        {s.specular[0], s.specular[1], s.specular[2], s.shininess},
    };
}
}

bool initialize() {
    try {
        Mesh mesh = sphere();
        index_count = static_cast<uint32_t>(mesh.indices.size());
        createBuffer(vertices, mesh.vertices.size()*sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        createBuffer(indices, mesh.indices.size()*sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        writeBuffer(vertices, mesh.vertices.data(), mesh.vertices.size()*sizeof(Vertex));
        writeBuffer(indices, mesh.indices.data(), mesh.indices.size()*sizeof(uint32_t));
        createDescriptor();
        createPipeline();
        return true;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        shutdown();
        return false;
    }
}
void update(double /*time*/) {
    ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(355, 460), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Lab 2 - Camera and lighting")) {
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat3("Camera XYZ", settings.camera, -8, 8);
            ImGui::SliderFloat("Yaw", &settings.rotation[0], -180, 180);
            ImGui::SliderFloat("Pitch", &settings.rotation[1], -89, 89);
            ImGui::SliderFloat("Roll", &settings.rotation[2], -180, 180);
            ImGui::SliderFloat("FOV", &settings.fov, 25, 100);
        }
        if (ImGui::CollapsingHeader("Directional light", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("Azimuth", &settings.light_yaw, -180, 180);
            ImGui::SliderFloat("Elevation", &settings.light_pitch, -90, 90);
            ImGui::ColorEdit3("Light RGB", settings.light_color);
            ImGui::SliderFloat("Light intensity", &settings.light_intensity, 0, 2);
        }
        if (ImGui::CollapsingHeader("Ambient light", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::ColorEdit3("Ambient RGB", settings.ambient_color);
            ImGui::SliderFloat("Ambient intensity", &settings.ambient_intensity, 0, 1);
        }
        if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::ColorEdit3("Albedo", settings.albedo);
            ImGui::ColorEdit3("Specular RGB", settings.specular);
            ImGui::SliderFloat("Shininess", &settings.shininess, 1, 128);
        }
        if (ImGui::Button("Reset defaults")) settings = Settings{};
    }
    ImGui::End();
}
void render(const graphics::internal::FrameData& fd) {
    auto& context = graphics::internal::context;
    const Uniforms data = makeUniforms();
    writeBuffer(uniform, &data, sizeof(data));
    
    check(vkResetCommandBuffer(fd.command_buffer, 0));
    
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    
    check(vkBeginCommandBuffer(fd.command_buffer, &begin));
    
    VkClearValue clear[2]{};
    clear[0].color = {{0.07f, 0.09f, 0.13f, 1}};
    clear[1].depthStencil.depth = 1;
    const VkRenderPassBeginInfo pass = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = context.render_pass, .framebuffer = fd.framebuffer,
        .renderArea = {.extent = context.swapchain_extent}, .clearValueCount = 2, .pClearValues = clear};
    vkCmdBeginRenderPass(fd.command_buffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    
    const VkViewport viewport = {0,0,static_cast<float>(context.swapchain_extent.width),
        static_cast<float>(context.swapchain_extent.height),0,1};
    
    const VkRect2D scissor = {{0,0}, context.swapchain_extent};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);
    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkDeviceSize offset = 0;
    
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &vertices.handle, &offset);
    vkCmdBindIndexBuffer(fd.command_buffer, indices.handle, 0, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
        pipeline_layout, 0, 1, &descriptor, 0, nullptr);
    
    vkCmdDrawIndexed(fd.command_buffer, index_count, 1, 0, 0, 0);
    vkCmdEndRenderPass(fd.command_buffer);
    check(vkEndCommandBuffer(fd.command_buffer));
}

void shutdown(){
    auto& context = graphics::internal::context;
    vkDeviceWaitIdle(context.device);
    if (pipeline) vkDestroyPipeline(context.device, pipeline, nullptr);
    if (pipeline_layout) vkDestroyPipelineLayout(context.device, pipeline_layout, nullptr);
    
    if (descriptor_pool) vkDestroyDescriptorPool(context.device, descriptor_pool, nullptr);
    if (descriptor_layout) vkDestroyDescriptorSetLayout(context.device, descriptor_layout, nullptr);
    
    for (VkShaderModule shader : shaders)
        if (shader) vkDestroyShaderModule(context.device, shader, nullptr);
    destroyBuffer(uniform);
    destroyBuffer(indices);
    destroyBuffer(vertices);
}
}
