#include <cstdint>
#include <climits>
#include <vector>
#include <iostream>
#include <fstream>
#include <cmath>

#include <veekay/veekay.hpp>

#include <imgui.h>
#include <vulkan/vulkan_core.h>

namespace {

constexpr float camera_fov = 70.0f;
constexpr float camera_near_plane = 0.01f;
constexpr float camera_far_plane = 100.0f;

struct Matrix {
    float m[4][4];
};

struct Vector {
    float x, y, z;
};

struct Vertex {
    Vector position;
};

struct ShaderConstants {
    Matrix projection;
    Matrix transform;
    Vector color;
};

struct VulkanBuffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
};

VkShaderModule vertex_shader_module;
VkShaderModule fragment_shader_module;
VkPipelineLayout pipeline_layout;
VkPipeline pipeline;

VulkanBuffer vertex_buffer;
VulkanBuffer index_buffer;

// === ИЗМЕНЕНО: Добавлены переменные для двойного вращения ===
Vector model_position = {0.0f, 0.0f, 5.0f};
float rotation_speed = 1.0f;  // НОВАЯ: Скорость вращения для UI
float rotation_x = 0.0f;      // НОВАЯ: Угол вращения вокруг X
float rotation_y = 0.0f;      // НОВАЯ: Угол вращения вокруг Y
Vector model_color = {0.5f, 1.0f, 0.7f};
bool model_spin = true;

Matrix identity() {
    Matrix result{};
    result.m[0][0] = 1.0f;
    result.m[1][1] = 1.0f;
    result.m[2][2] = 1.0f;
    result.m[3][3] = 1.0f;
    return result;
}

Matrix projection(float fov, float aspect_ratio, float near, float far) {
    Matrix result{};
    
    const float radians = fov * M_PI / 180.0f;
    const float cot = 1.0f / tanf(radians / 2.0f);
    
    result.m[0][0] = cot / aspect_ratio;
    result.m[1][1] = -cot; 
    result.m[2][3] = 1.0f;
    result.m[2][2] = far / (far - near);
    result.m[3][2] = (-near * far) / (far - near);
    
    return result;
}

Matrix translation(Vector vector) {
    Matrix result = identity();
    result.m[3][0] = vector.x;
    result.m[3][1] = vector.y;
    result.m[3][2] = vector.z;
    return result;
}

Matrix rotation(Vector axis, float angle) {
    Matrix result{};
    
    float length = sqrtf(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
    axis.x /= length;
    axis.y /= length;
    axis.z /= length;
    
    float sina = sinf(angle);
    float cosa = cosf(angle);
    float cosv = 1.0f - cosa;
    
    result.m[0][0] = (axis.x * axis.x * cosv) + cosa;
    result.m[0][1] = (axis.x * axis.y * cosv) + (axis.z * sina);
    result.m[0][2] = (axis.x * axis.z * cosv) - (axis.y * sina);
    
    result.m[1][0] = (axis.y * axis.x * cosv) - (axis.z * sina);
    result.m[1][1] = (axis.y * axis.y * cosv) + cosa;
    result.m[1][2] = (axis.y * axis.z * cosv) + (axis.x * sina);
    
    result.m[2][0] = (axis.z * axis.x * cosv) + (axis.y * sina);
    result.m[2][1] = (axis.z * axis.y * cosv) - (axis.x * sina);
    result.m[2][2] = (axis.z * axis.z * cosv) + cosa;
    
    result.m[3][3] = 1.0f;
    
    return result;
}

Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix result{};
    
    for (int j = 0; j < 4; j++) {
        for (int i = 0; i < 4; i++) {
            for (int k = 0; k < 4; k++) {
                result.m[j][i] += a.m[k][i] * b.m[j][k];  // ИСПРАВЛЕНО
            }
        }
    }
    
    return result;
}

VkShaderModule loadShaderModule(const char* path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    size_t size = file.tellg();
    std::vector<uint32_t> buffer(size / sizeof(uint32_t));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(buffer.data()), size);
    file.close();

    VkShaderModuleCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size,
        .pCode = buffer.data(),
    };

    VkShaderModule result;
    if (vkCreateShaderModule(veekay::app.vk_device, &info, nullptr, &result) != VK_SUCCESS) {
        return nullptr;
    }

    return result;
}

VulkanBuffer createBuffer(size_t size, void *data, VkBufferUsageFlags usage) {
    VkDevice& device = veekay::app.vk_device;
    VkPhysicalDevice& physical_device = veekay::app.vk_physical_device;
    
    VulkanBuffer result{};

    {
        VkBufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = size,
            .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };

        if (vkCreateBuffer(device, &info, nullptr, &result.buffer) != VK_SUCCESS) {
            std::cerr << "Failed to create Vulkan buffer\n";
            return {};
        }
    }

    {
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, result.buffer, &requirements);

        VkPhysicalDeviceMemoryProperties properties;
        vkGetPhysicalDeviceMemoryProperties(physical_device, &properties);

        const VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        uint32_t index = UINT_MAX;
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
            const VkMemoryType& type = properties.memoryTypes[i];

            if ((requirements.memoryTypeBits & (1 << i)) &&
                (type.propertyFlags & flags) == flags) {
                index = i;
                break;
            }
        }

        if (index == UINT_MAX) {
            std::cerr << "Failed to find required memory type\n";
            return {};
        }

        VkMemoryAllocateInfo info{
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = requirements.size,
            .memoryTypeIndex = index,
        };

        if (vkAllocateMemory(device, &info, nullptr, &result.memory) != VK_SUCCESS) {
            std::cerr << "Failed to allocate Vulkan buffer memory\n";
            return {};
        }

        if (vkBindBufferMemory(device, result.buffer, result.memory, 0) != VK_SUCCESS) {
            std::cerr << "Failed to bind Vulkan buffer memory\n";
            return {};
        }

        void* device_data;
        vkMapMemory(device, result.memory, 0, requirements.size, 0, &device_data);
        memcpy(device_data, data, size);
        vkUnmapMemory(device, result.memory);
    }

    return result;
}

void destroyBuffer(const VulkanBuffer& buffer) {
    VkDevice& device = veekay::app.vk_device;
    vkFreeMemory(device, buffer.memory, nullptr);
    vkDestroyBuffer(device, buffer.buffer, nullptr);
}

void initialize() {
    VkDevice& device = veekay::app.vk_device;

    vertex_shader_module = loadShaderModule("./shaders/shader.vert.spv");
    fragment_shader_module = loadShaderModule("./shaders/shader.frag.spv");
    
    if (!vertex_shader_module || !fragment_shader_module) {
        std::cerr << "Failed to load shaders\n";
        veekay::app.running = false;
        return;
    }

    VkPipelineShaderStageCreateInfo stage_infos[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertex_shader_module,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragment_shader_module,
            .pName = "main",
        }
    };

    VkVertexInputBindingDescription buffer_binding{
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };

    VkVertexInputAttributeDescription attributes[] = {
        {
            .location = 0,
            .binding = 0,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(Vertex, position),
        }
    };

    VkPipelineVertexInputStateCreateInfo input_state_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &buffer_binding,
        .vertexAttributeDescriptionCount = 1,
        .pVertexAttributeDescriptions = attributes,
    };

    VkPipelineInputAssemblyStateCreateInfo assembly_state_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };

    VkPipelineRasterizationStateCreateInfo raster_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_BACK_BIT,
        .frontFace = VK_FRONT_FACE_CLOCKWISE,
        .lineWidth = 1.0f,
    };

    VkPipelineMultisampleStateCreateInfo sample_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };

    VkViewport viewport{
        .x = 0.0f,
        .y = 0.0f,
        .width = static_cast<float>(veekay::app.window_width),
        .height = static_cast<float>(veekay::app.window_height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };

    VkRect2D scissor{
        .offset = {0, 0},
        .extent = {veekay::app.window_width, veekay::app.window_height},
    };

    VkPipelineViewportStateCreateInfo viewport_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .pViewports = &viewport,
        .scissorCount = 1,
        .pScissors = &scissor,
    };

    VkPipelineDepthStencilStateCreateInfo depth_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = true,
        .depthWriteEnable = true,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };

    VkPipelineColorBlendAttachmentState attachment_info{
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };

    VkPipelineColorBlendStateCreateInfo blend_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &attachment_info
    };

    VkPushConstantRange push_constants{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .size = sizeof(ShaderConstants),
    };

    VkPipelineLayoutCreateInfo layout_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_constants,
    };

    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &pipeline_layout) != VK_SUCCESS) {
        std::cerr << "Failed to create pipeline layout\n";
        veekay::app.running = false;
        return;
    }

    VkGraphicsPipelineCreateInfo pipeline_info{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = stage_infos,
        .pVertexInputState = &input_state_info,
        .pInputAssemblyState = &assembly_state_info,
        .pViewportState = &viewport_info,
        .pRasterizationState = &raster_info,
        .pMultisampleState = &sample_info,
        .pDepthStencilState = &depth_info,
        .pColorBlendState = &blend_info,
        .layout = pipeline_layout,
        .renderPass = veekay::app.vk_render_pass,
    };

    if (vkCreateGraphicsPipelines(device, nullptr, 1, &pipeline_info, nullptr, &pipeline) != VK_SUCCESS) {
        std::cerr << "Failed to create graphics pipeline\n";
        veekay::app.running = false;
        return;
    }

    // === ИЗМЕНЕНО: Заменен квадрат на октаэдр ===
    // === СОЗДАНИЕ ОКТАЭДРА (8 треугольных граней) ===
    
    Vertex vertices[] = {
        {{0.0f, 1.0f, 0.0f}},    // Верхняя вершина (0)
        {{0.0f, -1.0f, 0.0f}},   // Нижняя вершина (1)  
        {{1.0f, 0.0f, 0.0f}},    // Правая вершина (2)
        {{0.0f, 0.0f, 1.0f}},    // Дальняя вершина (3)
        {{-1.0f, 0.0f, 0.0f}},   // Левая вершина (4)
        {{0.0f, 0.0f, -1.0f}},   // Ближняя вершина (5)
    };

    // ИСПРАВЛЕННЫЕ индексы (по часовой стрелке при взгляде снаружи)
    uint32_t indices[] = {
        // Верхняя пирамида (4 треугольника)
        0, 3, 2,  // верх-даль-право
        0, 4, 3,  // верх-лево-даль
        0, 5, 4,  // верх-близ-лево
        0, 2, 5,  // верх-право-близ
        
        // Нижняя пирамида (4 треугольника)
        1, 2, 3,  // низ-право-даль
        1, 3, 4,  // низ-даль-лево
        1, 4, 5,  // низ-лево-близ
        1, 5, 2,  // низ-близ-право
    };

    vertex_buffer = createBuffer(sizeof(vertices), vertices,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    
    index_buffer = createBuffer(sizeof(indices), indices,
                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}

void shutdown() {
    VkDevice& device = veekay::app.vk_device;
    
    destroyBuffer(index_buffer);
    destroyBuffer(vertex_buffer);
    
    vkDestroyPipeline(device, pipeline, nullptr);
    vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
    vkDestroyShaderModule(device, fragment_shader_module, nullptr);
    vkDestroyShaderModule(device, vertex_shader_module, nullptr);
}

void update(double time) {
    // === ИЗМЕНЕНО: Обновлен интерфейс управления ===
    // Создание интерфейса управления октаэдром
    ImGui::Begin("Octahedron Controls");
    ImGui::InputFloat3("Position", reinterpret_cast<float*>(&model_position));
    ImGui::SliderFloat("Rotation Speed", &rotation_speed, 0.0f, 5.0f);  // НОВЫЙ: слайдер скорости
    ImGui::ColorEdit3("Color", reinterpret_cast<float*>(&model_color));
    ImGui::Checkbox("Auto Spin", &model_spin);
    ImGui::End();
    
    // === ИЗМЕНЕНО: Добавлена логика двойного вращения ===
    // Обновление анимации ДВОЙНОГО ВРАЩЕНИЯ
    if (model_spin) {
        rotation_x = float(time) * rotation_speed;           // Вращение вокруг X
        rotation_y = float(time) * rotation_speed * 0.7f;    // Вращение вокруг Y с другой скоростью
    }
    
    // Ограничение углов вращения
    rotation_x = fmodf(rotation_x, 2.0f * M_PI);
    rotation_y = fmodf(rotation_y, 2.0f * M_PI);
}

void render(VkCommandBuffer cmd, VkFramebuffer framebuffer) {
    vkResetCommandBuffer(cmd, 0);
    
    {
        VkCommandBufferBeginInfo info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };

        vkBeginCommandBuffer(cmd, &info);
    }

    {
        VkClearValue clear_color{.color = {{0.1f, 0.1f, 0.1f, 1.0f}}};
        VkClearValue clear_depth{.depthStencil = {1.0f, 0}};
        VkClearValue clear_values[] = {clear_color, clear_depth};

        VkRenderPassBeginInfo info{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = veekay::app.vk_render_pass,
            .framebuffer = framebuffer,
            .renderArea = {
                .extent = {veekay::app.window_width, veekay::app.window_height},
            },
            .clearValueCount = 2,
            .pClearValues = clear_values,
        };

        vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    }

    // Привязка графического конвейера
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    
    // Привязка вершинного буфера
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertex_buffer.buffer, &offset);
    
    // Привязка индексного буфера
    vkCmdBindIndexBuffer(cmd, index_buffer.buffer, offset, VK_INDEX_TYPE_UINT32);

    // === ИЗМЕНЕНО: Добавлено вычисление двойного вращения ===
    // Вычисление матриц преобразований для ДВОЙНОГО ВРАЩЕНИЯ
    Matrix proj = projection(
        camera_fov,
        float(veekay::app.window_width) / float(veekay::app.window_height),
        camera_near_plane, camera_far_plane
    );
    
    Matrix rot_x = rotation({1.0f, 0.0f, 0.0f}, rotation_x);
    Matrix rot_y = rotation({0.0f, 1.0f, 0.0f}, rotation_y);
    Matrix combined_rotation = multiply(rot_y, rot_x);
    Matrix trans = translation(model_position);
    
    // ИСПРАВЛЕНО: сначала вращение, потом перенос
    Matrix final_transform = multiply(trans, combined_rotation);

    ShaderConstants constants{
        .projection = proj,
        .transform = final_transform,
        .color = model_color,
    };
    
    vkCmdPushConstants(cmd, pipeline_layout,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                      0, sizeof(ShaderConstants), &constants);

    vkCmdDrawIndexed(cmd, 24, 1, 0, 0, 0);

    vkCmdEndRenderPass(cmd);
    vkEndCommandBuffer(cmd);
}

} // namespace

int main() {
    return veekay::run({
        .init = initialize,
        .shutdown = shutdown, 
        .update = update,
        .render = render,
    });
}