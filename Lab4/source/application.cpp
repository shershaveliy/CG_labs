#include "application.hpp"
#include "gpu.hpp"
#include "scene.hpp"
#include "shadow.hpp"
#include <imgui.h>
#include <exception>
#include <cstddef>
#include <iostream>

namespace application {
namespace {
using namespace scene;
using graphics::internal::context;
using gpu::check;

constexpr uint32_t object_count = 3; // Левая сфера, правая сфера, пол
constexpr uint32_t material_count = 3; // Три материала, у каждого своё альбедо
constexpr auto both_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto push_stages = VK_SHADER_STAGE_FRAGMENT_BIT; 
constexpr const char* material_names[] = {"Copper circuit", "Blue ceramic", "Stone tiles"}; // Имена в списках ImGui.
constexpr const char* object_names[] = {"Left sphere", "Right sphere", "Floor"}; // Для какой модели меняем текстуру

struct alignas(16) SceneUniforms {
    Matrix view_projection;
    float eye[4];
    float sun_dir[4];
    float sun_rgb[4];
    float ambient[4];
	Matrix sun_view_projection; //P*V солнца для выборки глубины из карты тени
};
struct alignas(16) ModelUniforms {
    Matrix model;
    float albedo_tint[4];
    float specular_shininess[4];
};
struct Push {
    float time;
    uint32_t animated;
};
// Проверяем раскладку std140 и размеры структур для GLSL
static_assert(sizeof(SceneUniforms) == 192 && offsetof(SceneUniforms, eye) == 64 &&
              offsetof(SceneUniforms, sun_view_projection) == 128);
static_assert(sizeof(ModelUniforms) == 96 && offsetof(ModelUniforms, specular_shininess) == 80);
static_assert(sizeof(Push) == 8);

struct DrawMesh {
    uint32_t index_count{};
    uint32_t first_index{};
    int32_t vertex_offset{};
};
struct Settings {
    float camera[3]{ 0, 3.0f, -8.0f };
    float angles[3]{ 0, -19, 0 };
    float fov = 49.f;
    float sun_angles[2]{ -140, 42 };
    float sun_color[3]{ 1.f, .94f, .83f };
    float sun_power = 1.05f;
    float material_tint[3]{ 1.f, 1.f, 1.f };
    float specular_color[3]{ .5f, .5f, .5f };
    float ambient_color[3]{ 1.f, 1.f, 1.f };
    float ambient = .18f;
    float shininess = 36.f;
    int material[object_count]{ 0, 1, 2 };
    bool animated = true;
	shadow::Settings shadow; //площадь, ближняя и дальняя плоскости, включение/выключение тени
};
Settings settings;
float seconds{};
gpu::Buffer vertices, indices;
gpu::Buffer scene_ubo, models_ubo;
VkDeviceSize model_stride{};
DrawMesh sphere_mesh, floor_mesh;
gpu::Image albedo[material_count];
VkSampler material_sampler{};
VkDescriptorPool descriptor_pool{};
VkDescriptorSetLayout scene_layout{}, material_layout{};
VkDescriptorSet scene_set{}, material_sets[material_count]{};
VkPipelineLayout pipeline_layout{};
VkPipeline main_pipeline{};
shadow::Map sun_shadow;
VkPipeline depth_pipeline{}; //отдельный конвеер только с глубиной для тени

// Строим геометрию, декодируем текстуры и загружаем всё на GPU
void loadResources() {
    Mesh mesh = sphere();
    const Mesh plane = floorMesh();
    // Сфера в начале буферов, пол — сразу за её вершинами и индексами
    sphere_mesh = { uint32_t(mesh.indices.size()), 0, 0 };
    floor_mesh = { uint32_t(plane.indices.size()), uint32_t(mesh.indices.size()), int32_t(mesh.vertices.size()) };
    mesh.vertices.insert(mesh.vertices.end(), plane.vertices.begin(), plane.vertices.end());
    mesh.indices.insert(mesh.indices.end(), plane.indices.begin(), plane.indices.end());
    gpu::Upload upload;
    upload.begin();
    upload.geometry(vertices, mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    upload.geometry(indices, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    upload.texture(albedo[0], "textures/copper_albedo.png", VK_FORMAT_R8G8B8A8_SRGB);
    upload.texture(albedo[1], "textures/ceramic_albedo.png", VK_FORMAT_R8G8B8A8_SRGB);
    upload.texture(albedo[2], "textures/stone_albedo.png", VK_FORMAT_R8G8B8A8_SRGB);
    upload.finish();
    // Один сэмплер (билинейная фильтрация, REPEAT) для всех альбедо
    const VkSamplerCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
    };
    check(vkCreateSampler(context.device, &info, nullptr, &material_sampler), "create material sampler");
}

VkDescriptorSetLayout setLayout(const VkDescriptorSetLayoutBinding* bindings, uint32_t count) {
    const VkDescriptorSetLayoutCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = count,
        .pBindings = bindings,
    };
    VkDescriptorSetLayout layout{};
    check(vkCreateDescriptorSetLayout(context.device, &info, nullptr, &layout), "create descriptor set layout");
    return layout;
}

VkDescriptorSet allocateSet(VkDescriptorSetLayout layout) {
    const VkDescriptorSetAllocateInfo alloc{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &layout,
    };
    VkDescriptorSet set{};
    check(vkAllocateDescriptorSets(context.device, &alloc, &set), "allocate descriptor set");
    return set;
}

// Записывает ссылку на UBO в binding=0. range — только доступный шейдеру кусок буфера
void bindBufferInfo(VkDescriptorSet set, VkDescriptorType type, VkBuffer buffer, VkDeviceSize range) {
    const VkDescriptorBufferInfo data{ buffer, 0, range };
    const VkWriteDescriptorSet write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = type,
        .pBufferInfo = &data,
    };
    vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
}

void bindImageInfo(VkDescriptorSet set, uint32_t binding, VkImageView view, VkSampler sampler, VkImageLayout layout) {
    const VkDescriptorImageInfo data{ sampler, view, layout };
    const VkWriteDescriptorSet write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set,
        .dstBinding = binding,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &data,
    };
    vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
}

// set=0 — общие данные кадра (обычный UBO). set=1 — по набору на материал (динамический UBO + альбедо)
void createDescriptors() {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(context.physical_device, &props);
    // Начало каждой динамической записи должно быть кратно minUniformBufferOffsetAlignment
    const auto alignment = props.limits.minUniformBufferOffsetAlignment;
    model_stride = ((sizeof(ModelUniforms) + alignment - 1) / alignment) * alignment;
    gpu::createBuffer(scene_ubo, sizeof(SceneUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
    gpu::createBuffer(models_ubo, model_stride * object_count, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
    const VkDescriptorSetLayoutBinding scene_bindings[]{
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, both_stages, nullptr },
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutBinding material_bindings[]{
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, both_stages, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
    };
    scene_layout = setLayout(scene_bindings, uint32_t(sizeof(scene_bindings) / sizeof(scene_bindings[0])));
    material_layout = setLayout(material_bindings, 2);
    const VkDescriptorPoolSize sizes[]{
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, material_count },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, material_count + 1 },
    };
    const VkDescriptorPoolCreateInfo pool_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1 + material_count,
        .poolSizeCount = 3,
        .pPoolSizes = sizes,
    };
    check(vkCreateDescriptorPool(context.device, &pool_info, nullptr, &descriptor_pool), "create descriptor pool");
    scene_set = allocateSet(scene_layout);
    bindBufferInfo(scene_set, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, scene_ubo.handle, sizeof(SceneUniforms));
    bindImageInfo(scene_set, 1, sun_shadow.image.view, sun_shadow.sampler, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL); // ЛР4: КАРТА В SET=0, ОБЩАЯ ДЛЯ ВСЕЙ СЦЕНЫ.
    // Каждый материал — свой set с общим models_ubo (range = одна запись) и своим альбедо
    for (uint32_t i = 0; i < material_count; ++i) {
        material_sets[i] = allocateSet(material_layout);
        bindBufferInfo(material_sets[i], VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, models_ubo.handle, sizeof(ModelUniforms));
        bindImageInfo(material_sets[i], 1, albedo[i].view, material_sampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    const VkDescriptorSetLayout layouts[]{ scene_layout, material_layout };
    const VkPushConstantRange push{ push_stages, 0, sizeof(Push) };
    const VkPipelineLayoutCreateInfo layout_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 2,
        .pSetLayouts = layouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    };
    check(vkCreatePipelineLayout(context.device, &layout_info, nullptr, &pipeline_layout), "create pipeline layout");
}

// Экранный конвейер: две стадии, один вершинный поток (Vertex), depth test, без cull/msaa
VkPipeline createPipeline(bool depth_only) {
    struct Modules {
        VkShaderModule vertex{}, fragment{};
        ~Modules() {
            if (fragment) vkDestroyShaderModule(context.device, fragment, nullptr);
            if (vertex) vkDestroyShaderModule(context.device, vertex, nullptr);
        }
    } modules;
    modules.vertex = gpu::shader(depth_only ? "shaders/shadow.vert.spv" : "shaders/lighting.vert.spv"); // ЛР4: ДЛЯ КАРТЫ НУЖНЫ ТОЛЬКО ПОЗИЦИИ.
    if (!depth_only) modules.fragment = gpu::shader("shaders/lighting.frag.spv"); // ЛР4: КАРТА ГЛУБИНЫ СТРОИТСЯ БЕЗ ФРАГМЕНТНОГО ШЕЙДЕРА.
    const VkPipelineShaderStageCreateInfo stages[]{
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = modules.vertex, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = modules.fragment, .pName = "main" },
    };
    // Один поток, три атрибута (position, normal, uv) — совпадают с layout(location) в lighting.vert
    const VkVertexInputBindingDescription binding{ 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
    const VkVertexInputAttributeDescription attributes[]{
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position) },
        { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal) },
        { 2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv) },
    };
    const VkPipelineVertexInputStateCreateInfo input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = depth_only ? 1u : 3u, .pVertexAttributeDescriptions = attributes, // ЛР4: ДЛЯ SHADOW.VERT ЧИТАЕМ ТОЛЬКО XYZ.
    };
    const VkPipelineInputAssemblyStateCreateInfo assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkPipelineViewportStateCreateInfo vp{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1,
    };
    const VkPipelineRasterizationStateCreateInfo raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
        .depthBiasEnable = VkBool32(depth_only),
        .lineWidth = 1.f,
    };
    const VkPipelineMultisampleStateCreateInfo samples{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineDepthStencilStateCreateInfo depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    const VkPipelineColorBlendAttachmentState color{
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = depth_only ? 0u : 1u, .pAttachments = depth_only ? nullptr : &color,
    };
    // Viewport и scissor задаются в кадре, т.к. размер поверхности может меняться
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS};
    const VkPipelineDynamicStateCreateInfo dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = depth_only ? 3u : 2u, .pDynamicStates = states,
    };
    const VkPipelineRenderingCreateInfo dynamic_rendering{ 
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 0,
        .depthAttachmentFormat = sun_shadow.format,
    };
    const VkGraphicsPipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = depth_only ? &dynamic_rendering : nullptr,
        .stageCount = depth_only ? 1u : 2u, .pStages = stages,
        .pVertexInputState = &input, .pInputAssemblyState = &assembly,
        .pViewportState = &vp, .pRasterizationState = &raster,
        .pMultisampleState = &samples, .pDepthStencilState = &depth,
        .pColorBlendState = &blend, .pDynamicState = &dynamic,
        .layout = pipeline_layout,
        .renderPass = depth_only ? VK_NULL_HANDLE : context.render_pass,
    };
    VkPipeline pipeline{};
    check(vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "create graphics pipeline");
    return pipeline;
}

// Пишем UBO сцены целиком и три записи моделей по выровненному шагу model_stride
void updateUniforms() {
    const VkExtent2D extent = context.swapchain_extent;
    const float aspect = float(extent.width) / float(extent.height);
    const Vec3 sun = sunDirection(settings.sun_angles[0], settings.sun_angles[1]);
    const auto& s = settings.shadow; // ЛР4: КОРОТКОЕ ИМЯ ДЛЯ ПАРАМЕТРОВ СВЕТА И ТЕНЕЙ.
    const Vec3 center{0, -.5f, .5f}; // ЛР4: СЕРЕДИНА ОБЛАСТИ СЦЕНЫ ДЛЯ СОЛНЕЧНОЙ КАРТЫ.
    const auto sun_view = lookAt(center + sun * 10.f, center); // ЛР4: СМЕСТИЛИСЬ ОТ СЦЕНЫ К СОЛНЦУ, ЗАТЕМ НАПРАВИЛИ ВЗГЛЯД ОБРАТНО.
    const auto sun_proj = orthographic(s.half_extent, .1f, 35.f); // ЛР4: ПАРАЛЛЕЛЬНЫЕ ЛУЧИ; КАМЕРА СВЕТА ПОКРЫВАЕТ РЕГУЛИРУЕМЫЙ КВАДРАТ.
    const SceneUniforms frame{
        perspective(aspect, settings.fov * rad) * cameraView(settings.camera, settings.angles),
        { settings.camera[0], settings.camera[1], settings.camera[2], 0 },
        {sun.x, sun.y, sun.z, s.enabled ? 1.f : 0.f}, // ЛР4: НАПРАВЛЕНИЕ СВЕТА И ПЕРЕКЛЮЧАТЕЛЬ ТЕНИ.
        { settings.sun_color[0] * settings.sun_power, settings.sun_color[1] * settings.sun_power, settings.sun_color[2] * settings.sun_power, 0 },
        { settings.ambient_color[0] * settings.ambient, settings.ambient_color[1] * settings.ambient,
         settings.ambient_color[2] * settings.ambient, 0 },
        sun_proj * sun_view, // ЛР4: ТА ЖЕ МАТРИЦА У ЗАПИСИ ГЛУБИНЫ И ВЫБОРКИ ИЗ КАРТЫ.
    };
    gpu::write(scene_ubo, 0, &frame, sizeof(frame));
    const float* tint = settings.material_tint;
    const float* spec = settings.specular_color;
    const ModelUniforms objects[object_count]{
        { translation(-1.25f, -.06f, .05f) * rotateY(.4f) * scale(.94f),{ tint[0],tint[1],tint[2],1 },{ spec[0],spec[1],spec[2],settings.shininess } },
        { translation(1.25f, -.24f, .45f) * scale(.76f),{ tint[0],tint[1],tint[2],1 },{ spec[0],spec[1],spec[2],settings.shininess } },
        { scale(1.f),{ .82f,.86f,.91f,1 },{ .35f,.35f,.35f,settings.shininess } },
    };
    for (uint32_t i = 0; i < object_count; ++i) {
        gpu::write(models_ubo, i * model_stride, &objects[i], sizeof(ModelUniforms));
    }
}

// Три draw-команды: две сферы (с mesh_vertex_offset=0) и пол (со сдвигом вершин)
// Для пола push.animated=0; для левой сферы — settings.animated
void draw(VkCommandBuffer cmd, VkPipeline pipeline) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDeviceSize start = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.handle, &start);
    vkCmdBindIndexBuffer(cmd, indices.handle, 0, VK_INDEX_TYPE_UINT32);
    for (uint32_t i = 0; i < object_count; ++i) {
        const VkDescriptorSet sets[]{ scene_set, material_sets[settings.material[i]] };
        // Динамическое смещение выбирает запись модели внутри models_ubo
        const uint32_t offset = uint32_t(i * model_stride);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 2, sets, 1, &offset);
        if (pipeline == main_pipeline) { 
        const Push push{ seconds, i == 0 && settings.animated ? 1u : 0u };
        vkCmdPushConstants(cmd, pipeline_layout, push_stages, 0, sizeof(Push), &push);
        }
        const DrawMesh& mesh = i < 2 ? sphere_mesh : floor_mesh;
        vkCmdDrawIndexed(cmd, mesh.index_count, 1, mesh.first_index, mesh.vertex_offset, 0);
    }
}
} // namespace

// При ошибке частично созданные объекты тоже освобождаются через shutdown()
bool initialize() {
    try {
        loadResources();
        sun_shadow.create();
        createDescriptors();
        main_pipeline = createPipeline(false);
        depth_pipeline = createPipeline(true);
        return true;
    }
    catch (const std::exception& e) {
        std::cerr << "Initialization: " << e.what() << '\n';
        shutdown();
        return false;
    }
}

// ImGui-панель: материалы по объектам, камера, солнце, ambient, сброс
void update(double time) {
    seconds = float(time);
    ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(355, 580), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Lab 4 - Shadow mapping")) {
        if (ImGui::CollapsingHeader("Material per object", ImGuiTreeNodeFlags_DefaultOpen)) {
            for (uint32_t i = 0; i < object_count; ++i) {
                ImGui::Combo(object_names[i], &settings.material[i], material_names, material_count);
            }
            ImGui::Checkbox("Animate UV on left sphere", &settings.animated);
            ImGui::ColorEdit3("Sphere albedo tint", settings.material_tint);
            ImGui::ColorEdit3("Sphere specular RGB", settings.specular_color);
            ImGui::SliderFloat("Shininess", &settings.shininess, 4, 100);
        }
        if (ImGui::CollapsingHeader("Camera")) {
            ImGui::SliderFloat3("Camera XYZ", settings.camera, -12, 12);
            ImGui::SliderFloat("Yaw", &settings.angles[0], -180, 180);
            ImGui::SliderFloat("Pitch", &settings.angles[1], -89, 89);
            ImGui::SliderFloat("Roll", &settings.angles[2], -180, 180);
            ImGui::SliderFloat("FOV", &settings.fov, 25, 95);
        }
        if (ImGui::CollapsingHeader("Sun and ambient", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("Sun azimuth", &settings.sun_angles[0], -180, 180);
            ImGui::SliderFloat("Sun elevation", &settings.sun_angles[1], -90, 90);
            ImGui::ColorEdit3("Sun RGB", settings.sun_color);
            ImGui::SliderFloat("Sun power", &settings.sun_power, 0, 2);
            ImGui::ColorEdit3("Ambient RGB", settings.ambient_color);
            ImGui::SliderFloat("Ambient", &settings.ambient, 0, .7f);
        }
        auto& s = settings.shadow;
        if (ImGui::CollapsingHeader("Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Sun casts shadow", &s.enabled);
            ImGui::SliderFloat("Sun ortho half-size", &s.half_extent, 1.5f, 12.f);
            ImGui::Text("Sun coverage: %.1f x %.1f", 2.f*s.half_extent, 2.f*s.half_extent);
            ImGui::SliderFloat("Depth bias constant", &s.bias_constant, 0, 8);
            ImGui::SliderFloat("Depth bias slope", &s.bias_slope, 0, 5);
        }
        if (ImGui::Button("Reset defaults")) settings = Settings{};
    }
    ImGui::End();
}

// Записываем командный буфер: обновляем UBO, начинаем render pass, рисуем сцену, закрываем
// перед экранным проходом делаем проход карты теней
void render(const graphics::internal::FrameData& frame) {
    updateUniforms();
    VkCommandBuffer cmd = frame.command_buffer;
    check(vkResetCommandBuffer(cmd, 0), "reset frame");
    const VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    check(vkBeginCommandBuffer(cmd, &begin), "begin frame");
    sun_shadow.begin(cmd, settings.shadow);
    draw(cmd, depth_pipeline);
    sun_shadow.end(cmd);
    VkClearValue clear[2]{};
    clear[0].color = { { .025f, .041f, .065f, 1.f } };
    clear[1].depthStencil.depth = 1.f;
    const VkRenderPassBeginInfo pass{
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = context.render_pass, .framebuffer = frame.framebuffer,
        .renderArea = { .extent = context.swapchain_extent },
        .clearValueCount = 2, .pClearValues = clear,
    };
    vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
    gpu::viewport(cmd, context.swapchain_extent);
    draw(cmd, main_pipeline);
    vkCmdEndRenderPass(cmd);
    check(vkEndCommandBuffer(cmd), "end frame");
}

// Освобождаем ресурсы после vkDeviceWaitIdle, чтобы GPU их больше не использовал
void shutdown() {
    vkDeviceWaitIdle(context.device);
    if (main_pipeline) vkDestroyPipeline(context.device, main_pipeline, nullptr);
    if (depth_pipeline) vkDestroyPipeline(context.device, depth_pipeline, nullptr);
    if (pipeline_layout) vkDestroyPipelineLayout(context.device, pipeline_layout, nullptr);
    if (descriptor_pool) vkDestroyDescriptorPool(context.device, descriptor_pool, nullptr);
    if (material_layout) vkDestroyDescriptorSetLayout(context.device, material_layout, nullptr);
    if (scene_layout) vkDestroyDescriptorSetLayout(context.device, scene_layout, nullptr);
    if (material_sampler) vkDestroySampler(context.device, material_sampler, nullptr);
    for (gpu::Image& image : albedo) gpu::destroy(image);
    sun_shadow.destroy();
    gpu::destroy(models_ubo);
    gpu::destroy(scene_ubo);
    gpu::destroy(indices);
    gpu::destroy(vertices);
}
} // namespace application
