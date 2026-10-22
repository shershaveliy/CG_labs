#include "application.hpp"
#include "scene.hpp"
#include <imgui.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <cstring>
#include <cstddef>

namespace application {
    namespace {
        using namespace scene;

        struct Buffer {
            VkBuffer handle{};
            VmaAllocation allocation{};
            void* memory{};
        };

        //данные одного рисования
        struct Uniforms {
            Matrix matrix;
            float color[4];
        };
        //должно быть 80 байт (матрица смещение 0 и размер 64, цвет смещение 64 и размер 16)
        static_assert(sizeof(Uniforms) == 80 && offsetof(Uniforms, color) == 64);

        struct Object { // Структура сферы
            float position[3] = { 0,0,0 };
            float rotation[3] = { 0,0,0 };
            float size[3] = { 0.7f,0.7f,0.7f };
            float color[3] = { 1,1,1 };
            bool playing = false;
            float speed = 1, radius = 0.8f, height = 0.5f, spin = 45;
            double phase = 0;
            Buffer uniform;
            VkDescriptorSet descriptor{}; //у каждого объекта свой набор и свой uniform буфер
        };

        Object objects[2];
        Buffer vertices, indices;
        uint32_t index_count = 0;
        int selected = 0, projection_type = 0;
        float fov = 60, view_height = 6;
        double previous_time = -1;
        VkDescriptorSetLayout descriptor_layout{};
        VkDescriptorPool descriptor_pool{};
        VkPipelineLayout pipeline_layout{};
        VkPipeline pipeline{};
        VkShaderModule shaders[2]{};

        //обработка результатов Vulkan
        void check(VkResult result) {
            if (result != VK_SUCCESS) throw std::runtime_error("Vulkan operation failed");
        }

        //создаем буферы, выделяем память
        void createBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage) {
            const VkBufferCreateInfo info = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                //sType сообщает API, какая структура передана
                .size = size,
                .usage = usage,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE
            };

            const VmaAllocationCreateInfo allocation = {
                .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                .usage = VMA_MEMORY_USAGE_AUTO
                // VMA выбирает подходящий тип памяти
            };

            VmaAllocationInfo mapped{};

            check(vmaCreateBuffer(
                graphics::internal::context.allocator,
                &info,
                &allocation,
                &buffer.handle,
                &buffer.allocation,
                &mapped
            ));
            buffer.memory = mapped.pMappedData;
            // Сохраняем адрес, по которому CPU сможет записывать данные
        }
        //запись данных в созданный буфер
        void writeBuffer(Buffer& buffer, const void* data, size_t size) {
            std::memcpy(buffer.memory, data, size);
            check(vmaFlushAllocation(graphics::internal::context.allocator, buffer.allocation, 0, size));
        }
        //удаление буфера и освобождение памяти
        void destroyBuffer(Buffer& buffer) {
            if (buffer.handle) vmaDestroyBuffer(graphics::internal::context.allocator, buffer.handle, buffer.allocation);
            buffer = {};
        }
        //загрузка программы для GPU
        //шейдер сначала компилируется из GLSL в SPIR-V через glslc
        //функция читает полученный .spv и создаёт VkShaderModule
        VkShaderModule loadShader(const char* filename) {
            std::ifstream file(filename, std::ios::binary | std::ios::ate);

            if (!file) throw std::runtime_error("Shader not found: compile shaders and run from project root");
            std::streamsize size = file.tellg();

            if (size <= 0 || size % 4 != 0) throw std::runtime_error("Invalid SPIR-V file");
            std::vector<uint32_t> code(static_cast<size_t>(size) / 4);
            file.seekg(0);

            if (!file.read(reinterpret_cast<char*>(code.data()), size)) throw std::runtime_error("Cannot read shader");

            const VkShaderModuleCreateInfo info = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                .codeSize = static_cast<size_t>(size), .pCode = code.data() };
            VkShaderModule module{};

            check(vkCreateShaderModule(graphics::internal::context.device, &info, nullptr, &module));
            return module;
        }

        //устанавливает связь между шейдером и uniform-буферами
        void createDescriptors() {
            auto& context = graphics::internal::context;
            const VkDescriptorSetLayoutBinding binding = {
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_VERTEX_BIT };
            const VkDescriptorSetLayoutCreateInfo layout = {
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                .bindingCount = 1,
                .pBindings = &binding };
            check(vkCreateDescriptorSetLayout(context.device, &layout, nullptr, &descriptor_layout));
            const VkDescriptorPoolSize capacity = {
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 };
            const VkDescriptorPoolCreateInfo pool = {
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                .maxSets = 2,
                .poolSizeCount = 1,
                .pPoolSizes = &capacity };
            check(vkCreateDescriptorPool(context.device, &pool, nullptr, &descriptor_pool));
            for (Object& object : objects) {
                createBuffer(object.uniform, sizeof(Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
                const VkDescriptorSetAllocateInfo allocation = {
                    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                    .descriptorPool = descriptor_pool,
                    .descriptorSetCount = 1,
                    .pSetLayouts = &descriptor_layout };
                check(vkAllocateDescriptorSets(context.device, &allocation, &object.descriptor));
                const VkDescriptorBufferInfo buffer = {
                    object.uniform.handle, 0, sizeof(Uniforms) };
                const VkWriteDescriptorSet write = {
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = object.descriptor,
                    .dstBinding = 0,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    .pBufferInfo = &buffer };
                vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
            }
            const VkPipelineLayoutCreateInfo layout_info = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                .setLayoutCount = 1,
                .pSetLayouts = &descriptor_layout };
            check(vkCreatePipelineLayout(context.device, &layout_info, nullptr, &pipeline_layout));
        }
        // создаем общий графический конвейер для двух сфер
        void createPipeline() {
            auto& context = graphics::internal::context;
            shaders[0] = loadShader("shaders/sphere.vert.spv");
            shaders[1] = loadShader("shaders/sphere.frag.spv");

            //подключаем два шейдера
            const VkPipelineShaderStageCreateInfo stages[] = {
                {
                    .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage = VK_SHADER_STAGE_VERTEX_BIT,
                    .module = shaders[0],
                    .pName = "main"
                },{
                    .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
                    .module = shaders[1],
                    .pName = "main"
                }
            };
            //объясняем расположение вершин в памяти
            const VkVertexInputBindingDescription binding = {
                0, // номер вершинного binding.
                sizeof(Vertex), //шаг до следующей вершины: 24 байта
                VK_VERTEX_INPUT_RATE_VERTEX
                //следующая запись используется для следующей вершины
            };

            const VkVertexInputAttributeDescription attributes[] = {
                {
                    0, // location координат в шейдере
                    0, // номер vertex binding
                    VK_FORMAT_R32G32B32_SFLOAT,
                    // Три float по 32 бита.
                    offsetof(Vertex, position)
                    // смещение координат внутри Vertex: 0
                },
                {
                    1, // location цвета в шейдере
                    0,
                    VK_FORMAT_R32G32B32_SFLOAT,
                    offsetof(Vertex, color)
                    // сещение цвета:12 байтов
                }
            };

            const VkPipelineVertexInputStateCreateInfo vertex_input = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                .vertexBindingDescriptionCount = 1,
                .pVertexBindingDescriptions = &binding,
                .vertexAttributeDescriptionCount = 2,
                .pVertexAttributeDescriptions = attributes
            };//два атрибута в каждой записи координаты и цвет

            const VkPipelineInputAssemblyStateCreateInfo assembly = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
                // каждые три индекса отдельный треугольник
            };

            //указываем количество областей вывода
            const VkPipelineViewportStateCreateInfo viewport = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                .viewportCount = 1,
                .scissorCount = 1
            };

            //настраиваем заполнение треугольников.
            const VkPipelineRasterizationStateCreateInfo rasterization = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                .polygonMode = VK_POLYGON_MODE_FILL,
                // рисовать заполненные треугольники

                .cullMode = VK_CULL_MODE_NONE,
                // не отбрасывать задние стороны

                .lineWidth = 1
            };

            //без MSAA!!!!!
            const VkPipelineMultisampleStateCreateInfo samples = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT
            };
            //Включаем проверку глубины
            const VkPipelineDepthStencilStateCreateInfo depth = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
                .depthTestEnable = VK_TRUE,
                // проверять глубину нового фрагмента
                .depthWriteEnable = VK_TRUE,
                // После успешной проверки сохранять его глубину
                .depthCompareOp = VK_COMPARE_OP_LESS
                // мменьшее значение глубины считается более близким
            };
            //Разрешаем запись всех компонент цвета
            const VkPipelineColorBlendAttachmentState attachment = {
                .colorWriteMask =
                    VK_COLOR_COMPONENT_R_BIT |
                    VK_COLOR_COMPONENT_G_BIT |
                    VK_COLOR_COMPONENT_B_BIT |
                    VK_COLOR_COMPONENT_A_BIT
            };
            //смешивание прозразных цветов выключено. цвет нового фрагмента полностью заменяет старый
            const VkPipelineColorBlendStateCreateInfo blend = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                .attachmentCount = 1,
                .pAttachments = &attachment
            };
            //объявляем изменяемые во время записи команд настройки
            const VkDynamicState states[] = {
                VK_DYNAMIC_STATE_VIEWPORT,
                VK_DYNAMIC_STATE_SCISSOR
            };
            const VkPipelineDynamicStateCreateInfo dynamic = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                .dynamicStateCount = 2,
                .pDynamicStates = states
            };
            //объединяем настройки
            const VkGraphicsPipelineCreateInfo info = {
                .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                .stageCount = 2,
                .pStages = stages,
                .pVertexInputState = &vertex_input,
                .pInputAssemblyState = &assembly,
                .pViewportState = &viewport,
                .pRasterizationState = &rasterization,
                .pMultisampleState = &samples,
                .pDepthStencilState = &depth,
                .pColorBlendState = &blend,
                .pDynamicState = &dynamic,
                .layout = pipeline_layout,
                .renderPass = context.render_pass
            };

            check(vkCreateGraphicsPipelines(
                context.device,
                VK_NULL_HANDLE,
                1,
                &info,
                nullptr,
                &pipeline
            ));
        }
    }

    //расчёт матрицы и цвета конкретной сферы
    Uniforms uniformsFor(const Object& object){
        // const Object& — читаем состояние сферы без изменения
        // и без копирования всей структуры

        float t = static_cast<float>(std::fmod(object.phase, 2.0 * pi));
        float spin = static_cast<float>(std::fmod(object.phase * object.spin, 360.0));
        float radians = pi / 180;
        Matrix model =
            translation(
                object.position[0] +
                object.radius * std::sin(t),

                object.position[1] +
                object.height * std::sin(2 * t),

                object.position[2] +
                object.radius * (std::cos(t) - 1) / 2
            )
            * rotateZ(object.rotation[2] * radians)
            * rotateY((object.rotation[1] + spin) * radians)
            * rotateX(object.rotation[0] * radians)
            * scale(object.size[0],object.size[1],object.size[2]);

        // масштаб -> поворот x -> поворот y -> поворот z -> перенос
        auto extent = graphics::internal::context.swapchain_extent;
        float aspect =static_cast<float>(extent.width) / extent.height;
        Matrix projection = perspective(aspect, fov * radians);
        if (projection_type == 1) {
            projection = orthographic(aspect, view_height);
        }

        return {
            projection * translation(0, 0, 8) * model,
            // итоговая матрица Projection * View * Model
            // Камера находится в (0,0,-8) и смотрит в +Z
            {
                object.color[0],
                object.color[1],
                object.color[2],
                1
            }
        };
    }

    //сборка
    bool initialize(){
        try {
            Mesh mesh = sphere();
            index_count = static_cast<uint32_t>(mesh.indices.size());
            createBuffer(vertices, mesh.vertices.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            createBuffer(indices, mesh.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            writeBuffer(vertices, mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex));
            writeBuffer(indices, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t));
            objects[0].position[0] = -1.5f;
            objects[1].position[0] = 1.5f;
            objects[1].color[0] = 0.5f;
            createDescriptors();
            createPipeline();
            return true;
        }
        catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            shutdown();
            return false;
        }
    }

    //управление интерфейсом и временем. запускается каждый кадр
    void update(double time) {
        double dt = 0;
        if (previous_time >= 0) {
            dt = time - previous_time;
        } // dt — сколько секунд прошло после предыдущего кадра
        previous_time = time;
        for (Object& object : objects) {
            if (object.playing) {
                object.phase += dt * object.speed;
            }
        }
        // фаза увеличивается пропорционально времени
        // поэтому скорость не привязана к FPS
        //на паузе phase сохраняется

        //описание окна интерфейса
        ImGui::SetNextWindowSize(ImVec2(370, 480), ImGuiCond_FirstUseEver);
        ImGui::Begin("Lab 1 - Sphere - Grade 5");
        ImGui::Combo("Projection", &projection_type, "Perspective\0Orthographic\0");
        if (projection_type == 0) ImGui::SliderFloat("FOV", &fov, 25, 100);
        else ImGui::SliderFloat("View height", &view_height, 3, 12);
        ImGui::Combo("Object", &selected, "Sphere 1\0Sphere 2\0");
        Object& object = objects[selected];
        
        //Все следующие ползунки меняют выбранную сферу
        ImGui::SliderFloat3("Position", object.position, -3, 3);
        ImGui::SliderFloat3("Rotation", object.rotation, -180, 180);
        ImGui::SliderFloat3("Scale", object.size, 0.1f, 2);
        ImGui::ColorEdit3("Color", object.color);
        ImGui::Checkbox("Play", &object.playing);
        ImGui::SliderFloat("Speed", &object.speed, 0.1f, 3);
        ImGui::SliderFloat("Radius", &object.radius, 0, 1.5f);
        ImGui::SliderFloat("Height", &object.height, 0, 1);
        ImGui::SliderFloat("Spin", &object.spin, 0, 180);
        if (ImGui::Button("Reset animation")) object.phase = 0;
        ImGui::End();
    }
    //обновление данных и запись рисования двух сфер
    void render(const graphics::internal::FrameData& fd){
        auto& context = graphics::internal::context;
        // prepare() в стартовом main дождался предыдущего кадра, теперь ubo можно менять
        for (Object& object : objects){
            Uniforms uniforms = uniformsFor(object);
            writeBuffer(object.uniform, &uniforms, sizeof(uniforms));
        }// записываем матрицу и цвет в отдельный буфер объекта

        // начинаем новую запись команд
        check(vkResetCommandBuffer(fd.command_buffer, 0));
        // Сбрасываем прошлую запись
        const VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        check(vkBeginCommandBuffer(fd.command_buffer, &begin));

        //задаём начальное состояние изображений
        VkClearValue clear[2]{};
        clear[0].color = { { 0.07f, 0.09f, 0.13f, 1 } };
        clear[1].depthStencil.depth = 1;
        const VkRenderPassBeginInfo pass = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = context.render_pass, .framebuffer = fd.framebuffer,
            .renderArea = { .extent = context.swapchain_extent }, .clearValueCount = 2, .pClearValues = clear };
        vkCmdBeginRenderPass(fd.command_buffer, &pass, VK_SUBPASS_CONTENTS_INLINE);

        //Начинаем рисование в изображения текущего framebuffer
        // Определяем экранную область
        const VkViewport viewport = { 0,0,static_cast<float>(context.swapchain_extent.width),
            static_cast<float>(context.swapchain_extent.height),0,1 };
        const VkRect2D scissor = { { 0,0 }, context.swapchain_extent };
        vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
        vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);

        // подключаем общий конвейер и геометрию
        vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &vertices.handle, &offset);
        vkCmdBindIndexBuffer(fd.command_buffer, indices.handle, 0, VK_INDEX_TYPE_UINT32);

        //рисуем объекты с разными наборами данных
        for (Object& object : objects) {
            // обе сферы используют одну геометрию, но разные наборы дескрипторов и матрицы!!!!
            vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                pipeline_layout, 0, 1, &object.descriptor, 0, nullptr);
            vkCmdDrawIndexed(fd.command_buffer, index_count, 1, 0, 0, 0);
        }
        vkCmdEndRenderPass(fd.command_buffer);
        check(vkEndCommandBuffer(fd.command_buffer));
    }
    //удаление ресурсов, вызывается при завершении программы
    void shutdown() {
        auto& context = graphics::internal::context;
        vkDeviceWaitIdle(context.device);
        if (pipeline) vkDestroyPipeline(context.device, pipeline, nullptr);
        if (pipeline_layout) vkDestroyPipelineLayout(context.device, pipeline_layout, nullptr);
        if (descriptor_pool) vkDestroyDescriptorPool(context.device, descriptor_pool, nullptr);
        if (descriptor_layout) vkDestroyDescriptorSetLayout(context.device, descriptor_layout, nullptr);
        for (VkShaderModule shader : shaders)
            if (shader) vkDestroyShaderModule(context.device, shader, nullptr);
        for (Object& object : objects) destroyBuffer(object.uniform);
        destroyBuffer(indices);
        destroyBuffer(vertices);
    }
}
