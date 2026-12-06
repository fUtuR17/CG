// Последовательность действий, чтобы скопировать данные из RAM в VRAM следующая :
// Создать объект буфера Vulkan(VkBuffer)
// Выделить VRAM память(получить VkDeviceMemory или смещение для него)
// Получить указатель на память VRAM путём отображения(memory mapping)
// Скопировать массив данных(memcpy from VRAM to RAM)


#include "application.hpp"
#include "texture.hpp"

#include <imgui.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <iostream>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <vector>

namespace application {

struct Vertex {
    float position[3];
    float uv[2];
    float normal[3];
};

VkBuffer vk_vertex_buffer;
VmaAllocation vk_vertex_buffer_allocation;
VkBuffer vk_index_buffer;
VmaAllocation vk_index_buffer_allocation;

constexpr glm::vec3 positions[] = {
    {1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
    {0, -1, 0}, {0, 0, 1}, {0, 0, -1},
};
constexpr uint32_t faces[] = {
    2, 4, 0,  2, 1, 4,  2, 5, 1,  2, 0, 5,
    3, 0, 4,  3, 4, 1,  3, 1, 5,  3, 5, 0,
};
constexpr uint32_t index_count = sizeof(faces) / sizeof(faces[0]);

bool createMesh()
{
    constexpr glm::vec2 uv[] = {{0.5f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
    Vertex vertices[index_count + 4]{};
    uint32_t indices[index_count + 6]{};

    // Each face has its own UV coordinates. The normals stay smooth.
    for (uint32_t i = 0; i < index_count; ++i) {
        const auto p = positions[faces[i]];
        const auto t = uv[i % 3];
        vertices[i] = {{p.x, p.y, p.z}, {t.x, t.y}, {p.x, p.y, p.z}};
        indices[i] = i;
    }

    // Пол лежит в мировой плоскости XZ, нормаль направлена вверх.
    const Vertex floor_vertices[] = {
        {{-8, -2, -8}, {0, 0}, {0, 1, 0}},
        {{ 8, -2, -8}, {8, 0}, {0, 1, 0}},
        {{ 8, -2,  8}, {8, 8}, {0, 1, 0}},
        {{-8, -2,  8}, {0, 8}, {0, 1, 0}},
    };
    std::memcpy(vertices + index_count, floor_vertices, sizeof(floor_vertices));
    const uint32_t floor_indices[] = {0, 2, 1, 0, 3, 2};
    for (uint32_t i = 0; i < 6; ++i) {
        indices[index_count + i] = index_count + floor_indices[i];
    }

    return uploadBuffer(vertices, sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                        vk_vertex_buffer, vk_vertex_buffer_allocation) &&
           uploadBuffer(indices, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                        vk_index_buffer, vk_index_buffer_allocation);
}

struct alignas(16) SceneUniforms
{
    glm::mat4 view_projection;

    // xyz — позиция камеры, w пока не используется.
    glm::vec4 camera_position;

    // xyz — направление света, w пока не используется.
    glm::vec4 directional_light_direction;

    // rgb — цвет, w — интенсивность.
    glm::vec4 directional_light_color;

    // rgb — цвет фонового света, w — интенсивность.
    glm::vec4 ambient_light;

    // x — количество PointLight,
    // y — количество SpotLight.
    glm::uvec4 light_counts;
    glm::mat4 light_view_projection;
};

// Данные конкретной рисуемой модели.
struct alignas(16) ModelUniforms
{
    glm::mat4 model;

    // rgb — базовый цвет материала.

    // rgb — цвет блика.
    glm::vec4 specular;

    // x — коэффициент блеска.
    // Остальные компоненты оставляем для будущих параметров.
    glm::vec4 material_parameters;
};

struct alignas(16) PointLight
{
    glm::vec4 position;
    glm::vec4 color;
};

constexpr uint32_t max_point_lights = 64;

struct alignas(16) SpotLight
{
    glm::vec4 position;
    glm::vec4 direction;
    glm::vec4 color;
    // x — внутренний угол, y — внешний угол (в градусах).
    glm::vec4 angles;
};

constexpr uint32_t max_spot_lights = 64;

static_assert(sizeof(SceneUniforms) % 16 == 0);
static_assert(sizeof(ModelUniforms) % 16 == 0);
static_assert(sizeof(PointLight) == 32);
static_assert(sizeof(SpotLight) == 64);

// Матрица преобразования, передаваемая в вершинный шейдер.
//struct alignas(16) GlobalUniforms {
//    glm::mat4 model;
//    glm::mat4 view;
//    glm::mat4 projection;
//    glm::vec4 color_multiplier;
//};
//
//static_assert(offsetof(GlobalUniforms, color_multiplier) == 3 * sizeof(glm::mat4));

// Значения, которыми пользователь управляет через ImGui.
bool use_perspective_projection = true;

glm::vec3 camera_position{
    9.0f,
    7.0f,
    13.0f
};

float camera_yaw_degrees = -125.0f;
float camera_pitch_degrees = -25.0f;
float camera_roll_degrees = 0.0f;
float camera_fov_degrees = 60.0f;

glm::vec3 object_position{ 0.0f, 0.0f, 0.0f };
glm::vec3 object_rotation_degrees{ 0.0f, 0.0f, 0.0f };
glm::vec3 object_scale{ 1.0f, 1.0f, 1.0f };

// Материал.
glm::vec3 specular_color{ 1.0f, 1.0f, 1.0f };
float material_shininess = 32.0f;

// Направленный источник.
glm::vec3 directional_light_direction{
    -1.0f,
    -1.0f,
    -1.0f
};

glm::vec3 directional_light_color{
    1.0f,
    1.0f,
    1.0f
};

float directional_light_intensity = 1.0f;

// Фоновое освещение.
glm::vec3 ambient_light_color{
    0.1f,
    0.1f,
    0.1f
};

float ambient_light_intensity = 1.0f;


bool animation_enabled = true;
bool animation_playing = true;
float animation_speed = 1.0f;
float trajectory_radius_x = 1.25f;
float trajectory_radius_y = 0.65f;
float trajectory_depth = 0.50f;
double animation_phase = 0.0;
double previous_update_time = -1.0;

// Буффер внешних ресурсов (аллокация такая же, как в вершинных и индексных буфферах, привязка будет другой)
// set = 0: общие данные сцены.
VkBuffer vk_uniform_buffer_scene;
VmaAllocation vk_uniform_buffer_scene_allocation;
SceneUniforms* vk_uniform_buffer_scene_memory;

// set = 1: данные конкретной модели.
VkBuffer vk_uniform_buffer_model;
VmaAllocation vk_uniform_buffer_model_allocation;
char* vk_uniform_buffer_model_memory;
uint32_t model_stride;

// set = 0, binding = 1: массив точечных источников.
VkBuffer vk_storage_buffer_point_lights;
VmaAllocation vk_storage_buffer_point_lights_allocation;
PointLight* vk_storage_buffer_point_lights_memory;

// set = 0, binding = 2: массив прожекторов.
VkBuffer vk_storage_buffer_spot_lights;
VmaAllocation vk_storage_buffer_spot_lights_allocation;
SpotLight* vk_storage_buffer_spot_lights_memory;

//Дескрипторы и надстройки над ними
VkDescriptorSetLayout vk_descriptor_set_layout_scene;
VkDescriptorSetLayout vk_descriptor_set_layout_model;

VkDescriptorPool vk_descriptor_pool;

VkDescriptorSet vk_descriptor_set_scene;
constexpr int texture_count = 3;
constexpr uint32_t model_count = 3;
const char* texture_names[texture_count] = {"Minecraft Moss", "Minecraft Stone", "Minecraft Oak Planks"};
const wchar_t* texture_files[texture_count] = {
    APP_TEXTURE_DIRECTORY L"/moss_block.png",
    APP_TEXTURE_DIRECTORY L"/stone.png",
    APP_TEXTURE_DIRECTORY L"/oak_planks.png",
};
Texture textures[texture_count];
VkSampler texture_sampler;
VkDescriptorSet material_sets[texture_count];
int selected_texture[model_count] = {0, 1, 0};
bool animated_texture = true;
float texture_time = 0.0f;

struct TexturePush {
    float time;
    uint32_t animated;
};

bool loadTextures()
{
    auto& context = graphics::internal::context;
    const VkSamplerCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
    };
    if (vkCreateSampler(context.device, &info, nullptr, &texture_sampler) != VK_SUCCESS) {
        return false;
    }
    for (int i = 0; i < texture_count; ++i) {
        if (!textures[i].load(texture_files[i])) {
            std::cerr << "Failed to load texture: " << texture_names[i] << "\n";
            return false;
        }
    }
    return true;
}

//Пайплайн
VkPipelineLayout vk_pipeline_layout;
VkPipeline vk_pipeline;
VkPipeline shadow_pipeline;
VkImage shadow_image;
VmaAllocation shadow_memory;
VkImageView shadow_view;
VkSampler shadow_sampler;
VkFormat shadow_format = VK_FORMAT_UNDEFINED;
constexpr uint32_t shadow_size = 2048;
bool shadow_initialized = false;
glm::vec2 shadow_area{18.0f, 18.0f};
float shadow_bias_constant = 1.25f;
float shadow_bias_slope = 1.75f;

bool createShadowMap()
{
    auto& context = graphics::internal::context;
    for (VkFormat format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context.physical_device, format, &properties);
        const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((properties.optimalTilingFeatures & needed) == needed) {
            shadow_format = format;
            break;
        }
    }
    if (shadow_format == VK_FORMAT_UNDEFINED) return false;
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = shadow_format,
        .extent = {shadow_size, shadow_size, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    const VmaAllocationCreateInfo allocation_info{.usage = VMA_MEMORY_USAGE_AUTO};
    if (vmaCreateImage(context.allocator, &image_info, &allocation_info,
                       &shadow_image, &shadow_memory, nullptr) != VK_SUCCESS) return false;
    const VkImageViewCreateInfo view_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = shadow_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = shadow_format,
        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1},
    };
    if (vkCreateImageView(context.device, &view_info, nullptr, &shadow_view) != VK_SUCCESS) return false;
    const VkSamplerCreateInfo sampler_info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .compareEnable = VK_TRUE,
        .compareOp = VK_COMPARE_OP_LESS,
        .maxLod = 0.0f,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
    };
    return vkCreateSampler(context.device, &sampler_info, nullptr, &shadow_sampler) == VK_SUCCESS;
}

void destroyApplicationResources() {
    auto& context = graphics::internal::context;

    if (shadow_pipeline) vkDestroyPipeline(context.device, shadow_pipeline, nullptr);
    shadow_pipeline = VK_NULL_HANDLE;
    if (shadow_sampler) vkDestroySampler(context.device, shadow_sampler, nullptr);
    shadow_sampler = VK_NULL_HANDLE;
    if (shadow_view) vkDestroyImageView(context.device, shadow_view, nullptr);
    shadow_view = VK_NULL_HANDLE;
    if (shadow_image) vmaDestroyImage(context.allocator, shadow_image, shadow_memory);
    shadow_image = VK_NULL_HANDLE;
    shadow_initialized = false;

    if (vk_pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(context.device, vk_pipeline, nullptr);
        vk_pipeline = VK_NULL_HANDLE;
    }

    if (vk_descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(
            context.device,
            vk_descriptor_pool,
            nullptr
        );

        vk_descriptor_pool = VK_NULL_HANDLE;

        // Наборы уничтожаются вместе с descriptor pool.
        vk_descriptor_set_scene = VK_NULL_HANDLE;
    }

    if (vk_pipeline_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(context.device, vk_pipeline_layout, nullptr);
        vk_pipeline_layout = VK_NULL_HANDLE;
    }

    if (vk_descriptor_set_layout_model != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(
            context.device,
            vk_descriptor_set_layout_model,
            nullptr
        );
        vk_descriptor_set_layout_model = VK_NULL_HANDLE;
    }

    if (vk_descriptor_set_layout_scene != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(
            context.device,
            vk_descriptor_set_layout_scene,
            nullptr
        );
        vk_descriptor_set_layout_scene = VK_NULL_HANDLE;
    }

    for (auto& texture : textures) texture.destroy();
    if (texture_sampler) {
        vkDestroySampler(context.device, texture_sampler, nullptr);
        texture_sampler = VK_NULL_HANDLE;
    }

    if (vk_storage_buffer_point_lights != VK_NULL_HANDLE) {
        vmaDestroyBuffer(
            context.allocator,
            vk_storage_buffer_point_lights,
            vk_storage_buffer_point_lights_allocation
        );

        vk_storage_buffer_point_lights = VK_NULL_HANDLE;
        vk_storage_buffer_point_lights_allocation = nullptr;
        vk_storage_buffer_point_lights_memory = nullptr;
    }

    if (vk_storage_buffer_spot_lights != VK_NULL_HANDLE) {
        vmaDestroyBuffer(
            context.allocator,
            vk_storage_buffer_spot_lights,
            vk_storage_buffer_spot_lights_allocation
        );

        vk_storage_buffer_spot_lights = VK_NULL_HANDLE;
        vk_storage_buffer_spot_lights_allocation = nullptr;
        vk_storage_buffer_spot_lights_memory = nullptr;
    }

    if (vk_uniform_buffer_model != VK_NULL_HANDLE) {
        vmaDestroyBuffer(
            context.allocator,
            vk_uniform_buffer_model,
            vk_uniform_buffer_model_allocation
        );

        vk_uniform_buffer_model = VK_NULL_HANDLE;
        vk_uniform_buffer_model_allocation = nullptr;
        vk_uniform_buffer_model_memory = nullptr;
    }

    if (vk_uniform_buffer_scene != VK_NULL_HANDLE) {
        vmaDestroyBuffer(
            context.allocator,
            vk_uniform_buffer_scene,
            vk_uniform_buffer_scene_allocation
        );

        vk_uniform_buffer_scene = VK_NULL_HANDLE;
        vk_uniform_buffer_scene_allocation = nullptr;
        vk_uniform_buffer_scene_memory = nullptr;
    }

    if (vk_index_buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(
            context.allocator,
            vk_index_buffer,
            vk_index_buffer_allocation
        );
        vk_index_buffer = VK_NULL_HANDLE;
        vk_index_buffer_allocation = nullptr;
    }

    if (vk_vertex_buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(
            context.allocator,
            vk_vertex_buffer,
            vk_vertex_buffer_allocation
        );
        vk_vertex_buffer = VK_NULL_HANDLE;
        vk_vertex_buffer_allocation = nullptr;
    }
}

VkShaderModule loadShaderModule(const char* path) {
    auto& context = graphics::internal::context;

    const std::filesystem::path shader_path(std::u8string(reinterpret_cast<const char8_t*>(path)));
    std::ifstream file(shader_path, std::ios::binary | std::ios::ate);
    if (!file) {
        std::cerr << "Failed to open shader: " << path << '\n';
        return VK_NULL_HANDLE;
    }

    const std::streamsize file_size = file.tellg();
    if (file_size <= 0 || file_size % sizeof(uint32_t) != 0) {
        std::cerr << "Invalid shader file: " << path << '\n';
        return VK_NULL_HANDLE;
    }

    std::vector<uint32_t> code(
        static_cast<size_t>(file_size) / sizeof(uint32_t)
    );

    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(code.data()), file_size)) {
        std::cerr << "Failed to read shader: " << path << '\n';
        return VK_NULL_HANDLE;
    }

    const VkShaderModuleCreateInfo shader_module_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = static_cast<size_t>(file_size),
        .pCode = code.data(),
    };

    VkShaderModule shader_module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(
            context.device,
            &shader_module_info,
            nullptr,
            &shader_module) != VK_SUCCESS) {
        std::cerr << "Failed to create shader module\n";
        return VK_NULL_HANDLE;
    }

    return shader_module;
}

std::vector<PointLight> point_lights{
    {
        .position =
            glm::vec4{ 2.0f, 2.0f, 4.0f, 1.0f },

        .color =
            glm::vec4{ 1.0f, 0.8f, 0.6f, 0.0f }
    }
};

std::vector<SpotLight> spot_lights{
    {
        .position = glm::vec4{ -2.0f, 3.0f, 4.0f, 1.0f },
        .direction = glm::vec4{ 0.35f, -0.45f, -1.0f, 0.0f },
        .color = glm::vec4{ 0.6f, 0.8f, 1.0f, 0.0f },
        .angles = glm::vec4{ 15.0f, 25.0f, 0.0f, 0.0f },
    }
};

bool initialize() {
    // Для себя
    // 1. vertex_bindings — описание шага между вершинами.
    // 2. vertex_attributes — описание полей вершины.
    // 3. Создание pipeline — фрагмент пока не прислан.
    // 4. Создание буфера и заполнение его вершинами.

    auto& context = graphics::internal::context;

    ImGui::GetIO().FontGlobalScale = 1.5f;

    bool initialization_complete = false;
    struct InitializationGuard {
        bool& complete;
        ~InitializationGuard() {
            if (!complete) {
                destroyApplicationResources();
            }
        }
    } initialization_guard{ initialization_complete };

    // Описание буфферов, через которые поступают вершины
    VkVertexInputBindingDescription vertex_bindings[]{
        {
            .binding = 0,
            .stride = sizeof(Vertex),
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        },
    };

    // Для описания атрибутов вершин до их передачи в InputAssembler
    VkVertexInputAttributeDescription vertex_attributes[]{
        {
            .location = 0,
            .binding = 0,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(Vertex, position),
        },
        {
            .location = 1,
            .binding = 0,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(Vertex, uv),
        },
        {
            .location = 2,
            .binding = 0,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(Vertex, normal),
        },
    };

    if (!createMesh() || !loadTextures() || !createShadowMap()) {
        std::cerr << "Failed to create geometry, textures or shadow map\n";
        return false;
    }

    auto create_uniform_buffer = [&](
        VkDeviceSize size,
        VkBuffer& buffer,
        VmaAllocation& allocation,
        void*& mapped_memory
        ) -> bool {
            const VkBufferCreateInfo buffer_info = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = size,
                .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };

            const VmaAllocationCreateInfo allocation_info = {
                .flags =
                    VMA_ALLOCATION_CREATE_MAPPED_BIT |
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
                .usage = VMA_MEMORY_USAGE_AUTO,
            };

            VmaAllocationInfo created_allocation_info{};

            if (vmaCreateBuffer(
                context.allocator,
                &buffer_info,
                &allocation_info,
                &buffer,
                &allocation,
                &created_allocation_info) != VK_SUCCESS) {
                return false;
            }

            mapped_memory = created_allocation_info.pMappedData;
            return mapped_memory != nullptr;
        };

    void* scene_memory = nullptr;

    if (!create_uniform_buffer(
        sizeof(SceneUniforms),
        vk_uniform_buffer_scene,
        vk_uniform_buffer_scene_allocation,
        scene_memory)) {
        std::cerr << "Failed to create scene uniform buffer\n";
        return false;
    }

    vk_uniform_buffer_scene_memory =
        static_cast<SceneUniforms*>(scene_memory);

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(context.physical_device, &properties);
    const auto alignment = properties.limits.minUniformBufferOffsetAlignment;
    model_stride = static_cast<uint32_t>((sizeof(ModelUniforms) + alignment - 1) / alignment * alignment);

    void* model_memory = nullptr;

    if (!create_uniform_buffer(
        model_stride * model_count,
        vk_uniform_buffer_model,
        vk_uniform_buffer_model_allocation,
        model_memory)) {
        std::cerr << "Failed to create model uniform buffer\n";
        return false;
    }

    vk_uniform_buffer_model_memory =
        static_cast<char*>(model_memory);

    const VkDeviceSize point_lights_buffer_size =
        sizeof(PointLight) * max_point_lights;

    const VkBufferCreateInfo point_lights_buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = point_lights_buffer_size,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    const VmaAllocationCreateInfo point_lights_allocation_info = {
        .flags =
            VMA_ALLOCATION_CREATE_MAPPED_BIT |
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };

    VmaAllocationInfo point_lights_created_allocation{};

    if (vmaCreateBuffer(
            context.allocator,
            &point_lights_buffer_info,
            &point_lights_allocation_info,
            &vk_storage_buffer_point_lights,
            &vk_storage_buffer_point_lights_allocation,
            &point_lights_created_allocation) != VK_SUCCESS) {
        std::cerr << "Failed to create point lights buffer\n";
        return false;
    }

    vk_storage_buffer_point_lights_memory =
        static_cast<PointLight*>(
            point_lights_created_allocation.pMappedData
        );

    if (vk_storage_buffer_point_lights_memory == nullptr) {
        std::cerr << "Failed to map point lights buffer\n";
        return false;
    }

    const VkDeviceSize spot_lights_buffer_size =
        sizeof(SpotLight) * max_spot_lights;

    const VkBufferCreateInfo spot_lights_buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = spot_lights_buffer_size,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    const VmaAllocationCreateInfo spot_lights_allocation_info = {
        .flags =
            VMA_ALLOCATION_CREATE_MAPPED_BIT |
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };

    VmaAllocationInfo spot_lights_created_allocation{};

    if (vmaCreateBuffer(
            context.allocator,
            &spot_lights_buffer_info,
            &spot_lights_allocation_info,
            &vk_storage_buffer_spot_lights,
            &vk_storage_buffer_spot_lights_allocation,
            &spot_lights_created_allocation) != VK_SUCCESS) {
        std::cerr << "Failed to create spot lights buffer\n";
        return false;
    }

    vk_storage_buffer_spot_lights_memory =
        static_cast<SpotLight*>(
            spot_lights_created_allocation.pMappedData
        );

    if (vk_storage_buffer_spot_lights_memory == nullptr) {
        std::cerr << "Failed to map spot lights buffer\n";
        return false;
    }

    const VkDescriptorSetLayoutBinding scene_bindings[] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = 1,
            .stageFlags =
                VK_SHADER_STAGE_VERTEX_BIT |
                VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 3,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };

    const VkDescriptorSetLayoutCreateInfo scene_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 4,
        .pBindings = scene_bindings,
    };

    if (vkCreateDescriptorSetLayout(
        context.device,
        &scene_layout_info,
        nullptr,
        &vk_descriptor_set_layout_scene) != VK_SUCCESS) {
        std::cerr << "Failed to create scene descriptor set layout\n";
        return false;
    }

    const VkDescriptorSetLayoutBinding model_bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
         VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutCreateInfo model_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = model_bindings,
    };

    if (vkCreateDescriptorSetLayout(
        context.device,
        &model_layout_info,
        nullptr,
        &vk_descriptor_set_layout_model) != VK_SUCCESS) {
        std::cerr << "Failed to create model descriptor set layout\n";
        return false;
    }

    // Индекс в этом массиве соответствует номеру set в GLSL.
    const VkDescriptorSetLayout descriptor_set_layouts[] = {
        vk_descriptor_set_layout_scene, // set = 0
        vk_descriptor_set_layout_model, // set = 1
    };

    const VkPushConstantRange push_range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(TexturePush)};
    const VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 2,
        .pSetLayouts = descriptor_set_layouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    };

    if (vkCreatePipelineLayout(
        context.device,
        &pipeline_layout_info,
        nullptr,
        &vk_pipeline_layout) != VK_SUCCESS) {
        std::cerr << "Failed to create pipeline layout\n";
        return false;
    }

    const VkDescriptorPoolSize pool_sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, texture_count},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, texture_count + 1},
    };

    const VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1 + texture_count,
        .poolSizeCount = 4,
        .pPoolSizes = pool_sizes,
    };

    if (vkCreateDescriptorPool(
        context.device,
        &pool_info,
        nullptr,
        &vk_descriptor_pool) != VK_SUCCESS) {
        std::cerr << "Failed to create descriptor pool\n";
        return false;
    }

    const VkDescriptorSetLayout layouts[] = {
        vk_descriptor_set_layout_scene,
        vk_descriptor_set_layout_model,
        vk_descriptor_set_layout_model,
        vk_descriptor_set_layout_model,
    };
    VkDescriptorSet sets[1 + texture_count]{};
    const VkDescriptorSetAllocateInfo allocate_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_descriptor_pool,
        .descriptorSetCount = 1 + texture_count,
        .pSetLayouts = layouts,
    };
    if (vkAllocateDescriptorSets(context.device, &allocate_info, sets) != VK_SUCCESS) {
        return false;
    }
    vk_descriptor_set_scene = sets[0];
    std::copy_n(sets + 1, texture_count, material_sets);

    const VkDescriptorBufferInfo scene_buffer_info = {
        .buffer = vk_uniform_buffer_scene,
        .offset = 0,
        .range = sizeof(SceneUniforms),
    };

    const VkDescriptorBufferInfo model_buffer_info = {
        .buffer = vk_uniform_buffer_model,
        .offset = 0,
        .range = sizeof(ModelUniforms),
    };

    const VkDescriptorBufferInfo point_lights_buffer_descriptor = {
        .buffer = vk_storage_buffer_point_lights,
        .offset = 0,
        .range = sizeof(PointLight) * max_point_lights,
    };

    const VkDescriptorBufferInfo spot_lights_buffer_descriptor = {
        .buffer = vk_storage_buffer_spot_lights,
        .offset = 0,
        .range = sizeof(SpotLight) * max_spot_lights,
    };

    const VkDescriptorImageInfo shadow_descriptor{
        shadow_sampler, shadow_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
    };
    const VkWriteDescriptorSet descriptor_writes[] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk_descriptor_set_scene,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .pBufferInfo = &scene_buffer_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk_descriptor_set_scene,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &point_lights_buffer_descriptor,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk_descriptor_set_scene,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &spot_lights_buffer_descriptor,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk_descriptor_set_scene,
            .dstBinding = 3,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &shadow_descriptor,
        },
    };

    vkUpdateDescriptorSets(
        context.device,
        static_cast<uint32_t>(
            sizeof(descriptor_writes) / sizeof(descriptor_writes[0])
        ),
        descriptor_writes,
        0,
        nullptr
    );

    // Создание графического pipeline

    for (int i = 0; i < texture_count; ++i) {
        const VkDescriptorImageInfo image_info{
            texture_sampler, textures[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        const VkWriteDescriptorSet writes[] = {
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = material_sets[i],
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                .pBufferInfo = &model_buffer_info,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = material_sets[i],
                .dstBinding = 1,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &image_info,
            },
        };
        vkUpdateDescriptorSets(context.device, 2, writes, 0, nullptr);
    }

    const VkShaderModule vertex_shader =
        loadShaderModule(
            APP_SHADER_DIRECTORY "/shader.vert.spv"
        );

    const VkShaderModule fragment_shader =
        loadShaderModule(
            APP_SHADER_DIRECTORY "/shader.frag.spv"
        );

    if (vertex_shader == VK_NULL_HANDLE ||
        fragment_shader == VK_NULL_HANDLE) {
        if (vertex_shader != VK_NULL_HANDLE) {
            vkDestroyShaderModule(
                context.device,
                vertex_shader,
                nullptr
            );
        }

        if (fragment_shader != VK_NULL_HANDLE) {
            vkDestroyShaderModule(
                context.device,
                fragment_shader,
                nullptr
            );
        }

        return false;
    }

    const VkPipelineShaderStageCreateInfo shader_stages[] = {
        {
            .sType =
                VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertex_shader,
            .pName = "main",
        },
        {
            .sType =
                VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragment_shader,
            .pName = "main",
        },
    };

    const VkPipelineVertexInputStateCreateInfo vertex_input = {
    .sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,

    .vertexBindingDescriptionCount =
        sizeof(vertex_bindings) /
        sizeof(vertex_bindings[0]),

    .pVertexBindingDescriptions = vertex_bindings,

    .vertexAttributeDescriptionCount =
        sizeof(vertex_attributes) /
        sizeof(vertex_attributes[0]),

    .pVertexAttributeDescriptions = vertex_attributes,
    };

    const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType =
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,

        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        .primitiveRestartEnable = VK_FALSE,
    };

    const VkPipelineViewportStateCreateInfo viewport_state = {
        .sType =
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,

        .viewportCount = 1,
        .scissorCount = 1,
    };

    const VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType =
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,

        .depthClampEnable = VK_FALSE,
        .rasterizerDiscardEnable = VK_FALSE,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = VK_FALSE,
        .lineWidth = 1.0f,
    };

    const VkPipelineMultisampleStateCreateInfo multisampling = {
        .sType =
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,

        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        .sampleShadingEnable = VK_FALSE,
    };

    const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
    .sType =
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,

        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
        .depthBoundsTestEnable = VK_FALSE,
        .stencilTestEnable = VK_FALSE,
    };

    const VkPipelineColorBlendAttachmentState color_attachment = {
    .blendEnable = VK_FALSE,

    .colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT,
    };

    const VkPipelineColorBlendStateCreateInfo color_blending = {
        .sType =
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,

        .logicOpEnable = VK_FALSE,
        .attachmentCount = 1,
        .pAttachments = &color_attachment,
    };

    const VkDynamicState dynamic_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };

    const VkPipelineDynamicStateCreateInfo dynamic_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount =
            sizeof(dynamic_states) / sizeof(dynamic_states[0]),
        .pDynamicStates = dynamic_states,
    };

    const VkGraphicsPipelineCreateInfo pipeline_info = {
    .sType =
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,

    .stageCount =
        sizeof(shader_stages) /
        sizeof(shader_stages[0]),

    .pStages = shader_stages,
    .pVertexInputState = &vertex_input,
    .pInputAssemblyState = &input_assembly,
    .pViewportState = &viewport_state,
    .pRasterizationState = &rasterization,
    .pMultisampleState = &multisampling,
    .pDepthStencilState = &depth_stencil,
    .pColorBlendState = &color_blending,
    .pDynamicState = &dynamic_state,

    .layout = vk_pipeline_layout,
    .renderPass = context.render_pass,
    .subpass = 0,
    };

    const VkResult pipeline_result =
        vkCreateGraphicsPipelines(
            context.device,
            VK_NULL_HANDLE,
            1,
            &pipeline_info,
            nullptr,
            &vk_pipeline
        );

    vkDestroyShaderModule(
        context.device,
        vertex_shader,
        nullptr
    );

    vkDestroyShaderModule(
        context.device,
        fragment_shader,
        nullptr
    );

    if (pipeline_result != VK_SUCCESS) {
        std::cerr << "Failed to create graphics pipeline\n";
        return false;
    }

    // Отдельный depth-only pipeline: только position и один vertex shader.
    const VkShaderModule shadow_shader = loadShaderModule(APP_SHADER_DIRECTORY "/shadow.vert.spv");
    if (!shadow_shader) return false;
    const VkPipelineShaderStageCreateInfo shadow_stage{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_VERTEX_BIT,
        .module = shadow_shader,
        .pName = "main",
    };
    auto shadow_vertex_input = vertex_input;
    shadow_vertex_input.vertexAttributeDescriptionCount = 1;
    auto shadow_rasterization = rasterization;
    shadow_rasterization.depthBiasEnable = VK_TRUE;
    const VkDynamicState shadow_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS,
    };
    const VkPipelineDynamicStateCreateInfo shadow_dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 3,
        .pDynamicStates = shadow_states,
    };
    const VkPipelineRenderingCreateInfo rendering_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 0,
        .depthAttachmentFormat = shadow_format,
    };
    auto shadow_info = pipeline_info;
    shadow_info.pNext = &rendering_info;
    shadow_info.stageCount = 1;
    shadow_info.pStages = &shadow_stage;
    shadow_info.pVertexInputState = &shadow_vertex_input;
    shadow_info.pRasterizationState = &shadow_rasterization;
    shadow_info.pColorBlendState = nullptr;
    shadow_info.pDynamicState = &shadow_dynamic;
    shadow_info.renderPass = VK_NULL_HANDLE;
    const VkResult shadow_result = vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE,
        1, &shadow_info, nullptr, &shadow_pipeline);
    vkDestroyShaderModule(context.device, shadow_shader, nullptr);
    if (shadow_result != VK_SUCCESS) {
        std::cerr << "Failed to create shadow pipeline\n";
        return false;
    }

    initialization_complete = true;
    return true;
}

void shutdown() {
    auto& context = graphics::internal::context;
    vkQueueWaitIdle(context.graphics_queue);
    destroyApplicationResources();
}

void update(double time) {
    texture_time = static_cast<float>(time);
    if (previous_update_time < 0.0) {
        previous_update_time = time;
    }

    const double frame_time = time - previous_update_time;
    previous_update_time = time;

    if (animation_enabled && animation_playing) {
        animation_phase += frame_time * animation_speed;
    }


    ImGui::SetNextWindowSize(ImVec2(470, 650), ImGuiCond_FirstUseEver);
    ImGui::Begin("Lab 4 - Shadow mapping");
    ImGui::Text("%.1f FPS", ImGui::GetIO().Framerate);
    ImGui::SeparatorText("Sun shadow map (2048 x 2048)");
    ImGui::SliderFloat2("Projection width / height", glm::value_ptr(shadow_area), 4.0f, 40.0f);
    ImGui::Text("Projection area: %.1f", shadow_area.x * shadow_area.y);
    ImGui::SliderFloat("Depth bias constant", &shadow_bias_constant, 0.0f, 8.0f);
    ImGui::SliderFloat("Depth bias slope", &shadow_bias_slope, 0.0f, 8.0f);
    ImGui::TextDisabled("Only the directional light casts shadows.");

    ImGui::Checkbox(
        "Perspective projection",
        &use_perspective_projection
    );

    ImGui::SeparatorText("Camera");

    ImGui::DragFloat3(
        "Camera position",
        glm::value_ptr(camera_position),
        0.05f
    );

    ImGui::SliderFloat(
        "Camera yaw",
        &camera_yaw_degrees,
        -180.0f,
        180.0f
    );

    ImGui::SliderFloat(
        "Camera pitch",
        &camera_pitch_degrees,
        -89.0f,
        89.0f
    );

    ImGui::SliderFloat(
        "Camera roll",
        &camera_roll_degrees,
        -180.0f,
        180.0f
    );

    ImGui::SliderFloat(
        "Camera FOV",
        &camera_fov_degrees,
        20.0f,
        120.0f
    );

    if (ImGui::Button("Reset camera")) {
        camera_position =
            glm::vec3{ 9.0f, 7.0f, 13.0f };

        camera_yaw_degrees = -125.0f;
        camera_pitch_degrees = -25.0f;
        camera_roll_degrees = 0.0f;
        camera_fov_degrees = 60.0f;
    }

    ImGui::DragFloat3(
        "Position",
        glm::value_ptr(object_position),
        0.05f,
        -10.0f,
        10.0f
    );

    ImGui::DragFloat3(
        "Rotation (degrees)",
        glm::value_ptr(object_rotation_degrees),
        1.0f,
        -360.0f,
        360.0f
    );

    ImGui::SliderFloat3(
        "Scale",
        glm::value_ptr(object_scale),
        0.05f,
        3.0f
    );

    ImGui::SeparatorText("Material");

    ImGui::Combo("Left texture", &selected_texture[0], texture_names, texture_count);
    ImGui::Combo("Right texture", &selected_texture[1], texture_names, texture_count);
    ImGui::Checkbox("Animate right texture", &animated_texture);

    ImGui::ColorEdit3(
        "Specular color",
        glm::value_ptr(specular_color)
    );

    ImGui::SliderFloat(
        "Shininess",
        &material_shininess,
        1.0f,
        256.0f,
        "%.0f",
        ImGuiSliderFlags_Logarithmic
    );

    ImGui::SeparatorText("Directional light");

    ImGui::DragFloat3(
        "Ray direction",
        glm::value_ptr(directional_light_direction),
        0.05f,
        -1.0f,
        1.0f
    );

    ImGui::ColorEdit3(
        "Light color",
        glm::value_ptr(directional_light_color)
    );

    ImGui::SliderFloat(
        "Light intensity",
        &directional_light_intensity,
        0.0f,
        10.0f
    );

    ImGui::SeparatorText("Ambient light");

    ImGui::ColorEdit3(
        "Ambient color",
        glm::value_ptr(ambient_light_color)
    );

    ImGui::SliderFloat(
        "Ambient intensity",
        &ambient_light_intensity,
        0.0f,
        2.0f
    );

    ImGui::SeparatorText("Point lights");

    if (point_lights.size() < max_point_lights &&
        ImGui::Button("Add point light")) {
        point_lights.push_back({
            .position =
                glm::vec4{ 0.0f, 2.0f, 2.0f, 1.0f },

            .color =
                glm::vec4{ 1.0f, 1.0f, 1.0f, 20.0f }
            });

    }

    if (point_lights.size() >= max_point_lights) {
        ImGui::TextDisabled("Maximum number of point lights reached");
    }

    for (size_t i = 0; i < point_lights.size();) {
        PointLight& light = point_lights[i];

        ImGui::PushID(static_cast<int>(i));

        ImGui::Text(
            "Point light %d",
            static_cast<int>(i + 1)
        );

        ImGui::DragFloat3(
            "Position",
            glm::value_ptr(light.position),
            0.05f
        );

        ImGui::ColorEdit3(
            "Color",
            glm::value_ptr(light.color)
        );

        ImGui::SliderFloat(
            "Intensity",
            &light.color.w,
            0.0f,
            100.0f
        );

        const bool remove =
            ImGui::Button("Remove");

        ImGui::Separator();
        ImGui::PopID();

        if (remove) {
            point_lights.erase(point_lights.begin() + i);
        }
        else {
            ++i;
        }
    }

    ImGui::SeparatorText("Spot lights");

    if (spot_lights.size() < max_spot_lights &&
        ImGui::Button("Add spot light")) {
        spot_lights.push_back({
            .position = glm::vec4{ 0.0f, 3.0f, 3.0f, 1.0f },
            .direction = glm::vec4{ 0.0f, -0.5f, -1.0f, 0.0f },
            .color = glm::vec4{ 1.0f, 1.0f, 1.0f, 30.0f },
            .angles = glm::vec4{ 15.0f, 25.0f, 0.0f, 0.0f },
        });
    }

    if (spot_lights.size() >= max_spot_lights) {
        ImGui::TextDisabled("Maximum number of spot lights reached");
    }

    for (size_t i = 0; i < spot_lights.size();) {
        SpotLight& light = spot_lights[i];

        ImGui::PushID(static_cast<int>(1000 + i));
        ImGui::Text("Spot light %d", static_cast<int>(i + 1));

        ImGui::DragFloat3(
            "Position",
            glm::value_ptr(light.position),
            0.05f
        );

        ImGui::DragFloat3(
            "Direction",
            glm::value_ptr(light.direction),
            0.05f,
            -1.0f,
            1.0f
        );

        ImGui::ColorEdit3(
            "Color",
            glm::value_ptr(light.color)
        );

        ImGui::SliderFloat(
            "Intensity",
            &light.color.w,
            0.0f,
            100.0f
        );

        ImGui::SliderFloat(
            "Inner angle",
            &light.angles.x,
            0.0f,
            89.0f
        );

        ImGui::SliderFloat(
            "Outer angle",
            &light.angles.y,
            0.0f,
            89.0f
        );

        light.angles.y = std::max(
            light.angles.y,
            light.angles.x
        );

        const bool remove = ImGui::Button("Remove");
        ImGui::Separator();
        ImGui::PopID();

        if (remove) {
            spot_lights.erase(spot_lights.begin() + i);
        } else {
            ++i;
        }
    }

    ImGui::SeparatorText("Trajectory animation");
    ImGui::Checkbox("Use animation", &animation_enabled);
    ImGui::Checkbox("Play", &animation_playing);

    ImGui::SameLine();
    if (ImGui::Button("Reset animation")) {
        animation_phase = 0.0;
    }

    ImGui::SliderFloat("Speed", &animation_speed, 0.0f, 5.0f);
    ImGui::SliderFloat("Radius X", &trajectory_radius_x, 0.0f, 3.0f);
    ImGui::SliderFloat("Radius Y", &trajectory_radius_y, 0.0f, 3.0f);
    ImGui::SliderFloat("Depth", &trajectory_depth, 0.0f, 2.0f);

    ImGui::End();
}


void drawScene(VkCommandBuffer command_buffer, bool shadow_pass)
{
    const VkDeviceSize vertex_buffer_offset = 0;

    vkCmdBindVertexBuffers(
        command_buffer,
        0,
        1,
        &vk_vertex_buffer,
        &vertex_buffer_offset
    );

    vkCmdBindIndexBuffer(
        command_buffer,
        vk_index_buffer,
        0,
        VK_INDEX_TYPE_UINT32
    );

    for (uint32_t i = 0; i < model_count; ++i) {
        const VkDescriptorSet sets[] = {vk_descriptor_set_scene, material_sets[selected_texture[i]]};
        const uint32_t offset = i * model_stride;
        const TexturePush effect{texture_time, i == 1 && animated_texture ? 1u : 0u};
        vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_pipeline_layout, 0, 2, sets, 1, &offset);
        if (!shadow_pass) {
            vkCmdPushConstants(command_buffer, vk_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(effect), &effect);
        }
        vkCmdDrawIndexed(command_buffer, i == 2 ? 6 : index_count, 1,
                         i == 2 ? index_count : 0, 0, 0);
    }

}

void render(const graphics::internal::FrameData& fd) {
    auto& context = graphics::internal::context;
    const float width =
        static_cast<float>(context.swapchain_extent.width);

    const float height =
        static_cast<float>(context.swapchain_extent.height);

    const float aspect =
        width / (height > 0.0f ? height : 1.0f);

    const float near_plane = 0.01f;
    const float far_plane = 1000.0f;

    glm::vec3 animated_offset{ 0.0f };
    float animated_rotation = 0.0f;

    if (animation_enabled) {
        const float phase = static_cast<float>(animation_phase);

        // Кривая с разными частотами по трём осям.
        animated_offset = {
            trajectory_radius_x * std::sin(phase),
            trajectory_radius_y * std::sin(2.0f * phase),
            trajectory_depth * std::cos(3.0f * phase),
        };

        animated_rotation = glm::degrees(phase);
    }

    glm::mat4 model{ 1.0f };
    model = glm::translate(model, object_position + animated_offset);
    model = glm::rotate(
        model,
        glm::radians(object_rotation_degrees.x),
        glm::vec3{ 1.0f, 0.0f, 0.0f }
    );
    model = glm::rotate(
        model,
        glm::radians(object_rotation_degrees.y + animated_rotation),
        glm::vec3{ 0.0f, 1.0f, 0.0f }
    );
    model = glm::rotate(
        model,
        glm::radians(object_rotation_degrees.z),
        glm::vec3{ 0.0f, 0.0f, 1.0f }
    );
    model = glm::scale(model, object_scale);

    const float camera_yaw =
        glm::radians(camera_yaw_degrees);

    const float camera_pitch =
        glm::radians(camera_pitch_degrees);

    const float camera_roll =
        glm::radians(camera_roll_degrees);

    glm::vec3 camera_forward{
        std::cos(camera_yaw) * std::cos(camera_pitch),
        std::sin(camera_pitch),
        std::sin(camera_yaw) * std::cos(camera_pitch)
    };

    camera_forward = glm::normalize(camera_forward);

    const glm::vec3 world_up{
        0.0f,
        1.0f,
        0.0f
    };

    const glm::vec3 camera_right =
        glm::normalize(
            glm::cross(camera_forward, world_up)
        );

    const glm::vec3 camera_up_without_roll =
        glm::normalize(
            glm::cross(camera_right, camera_forward)
        );

    const glm::vec3 camera_up =
        glm::normalize(
            std::cos(camera_roll) * camera_up_without_roll +
            std::sin(camera_roll) * camera_right
        );

    const glm::mat4 view = glm::lookAt(
        camera_position,
        camera_position + camera_forward,
        camera_up
    );

    glm::mat4 projection;
    if (use_perspective_projection) {
        projection = glm::perspective(
            glm::radians(camera_fov_degrees),
            aspect,
            near_plane,
            far_plane
        );
    } else {
        constexpr float half_height = 3.0f;
        projection = glm::ortho(
            -half_height * aspect,
            +half_height * aspect,
            -half_height,
            +half_height,
            near_plane,
            far_plane
        );
    }

    // В Vulkan ось Y экранных координат направлена вниз.
    projection[1][1] *= -1.0f;

    glm::vec3 safe_light_direction =
        directional_light_direction;

    if (glm::length(safe_light_direction) < 0.001f) {
        safe_light_direction =
            glm::vec3{ 0.0f, -1.0f, 0.0f };
    }
    else {
        safe_light_direction =
            glm::normalize(safe_light_direction);
    }

    if (!point_lights.empty()) {
        const VkDeviceSize point_lights_data_size =
            sizeof(PointLight) * point_lights.size();

        std::memcpy(
            vk_storage_buffer_point_lights_memory,
            point_lights.data(),
            point_lights_data_size
        );

        vmaFlushAllocation(
            context.allocator,
            vk_storage_buffer_point_lights_allocation,
            0,
            point_lights_data_size
        );
    }

    if (!spot_lights.empty()) {
        const VkDeviceSize spot_lights_data_size =
            sizeof(SpotLight) * spot_lights.size();

        std::memcpy(
            vk_storage_buffer_spot_lights_memory,
            spot_lights.data(),
            spot_lights_data_size
        );

        vmaFlushAllocation(
            context.allocator,
            vk_storage_buffer_spot_lights_allocation,
            0,
            spot_lights_data_size
        );
    }

    // LookAt смотрит вдоль лучей солнца; избегаем параллельного up.
    const glm::vec3 sun_center{0.0f};
    const glm::vec3 sun_up = std::abs(safe_light_direction.y) > 0.99f
        ? glm::vec3{0, 0, 1} : glm::vec3{0, 1, 0};
    const glm::mat4 sun_view = glm::lookAt(
        sun_center - safe_light_direction * 25.0f, sun_center, sun_up);
    glm::mat4 sun_projection = glm::ortho(-shadow_area.x * 0.5f, shadow_area.x * 0.5f,
        -shadow_area.y * 0.5f, shadow_area.y * 0.5f, 0.1f, 60.0f);
    sun_projection[1][1] *= -1.0f;

const SceneUniforms scene_uniforms = {
    .view_projection = projection * view,

    .camera_position =
        glm::vec4{ camera_position, 1.0f },

    .directional_light_direction =
        glm::vec4{ safe_light_direction, 0.0f },

    .directional_light_color =
        glm::vec4{
            directional_light_color,
            directional_light_intensity
        },

    .ambient_light =
        glm::vec4{
            ambient_light_color,
            ambient_light_intensity
        },

    .light_counts = glm::uvec4{
        static_cast<uint32_t>(point_lights.size()),
        static_cast<uint32_t>(spot_lights.size()),
        0,
        0
    },
    .light_view_projection = sun_projection * sun_view,
};

const ModelUniforms model_uniforms = {
    .model = model,

    .specular =
        glm::vec4{ specular_color, 1.0f },

    .material_parameters =
        glm::vec4{
            material_shininess,
            0.0f,
            0.0f,
            0.0f
        },
};

    std::memcpy(
        vk_uniform_buffer_scene_memory,
        &scene_uniforms,
        sizeof(scene_uniforms)
    );

    for (uint32_t i = 0; i < model_count; ++i) {
        ModelUniforms instance = model_uniforms;
        const float x = i == 0 ? -1.7f : 1.7f;
        instance.model = i == 2 ? glm::mat4(1.0f) :
            glm::translate(glm::mat4(1.0f), glm::vec3(x, 0, 0)) * model_uniforms.model;
        std::memcpy(vk_uniform_buffer_model_memory + i * model_stride, &instance, sizeof(instance));
    }

    vmaFlushAllocation(
        context.allocator,
        vk_uniform_buffer_scene_allocation,
        0,
        sizeof(scene_uniforms)
    );

    vmaFlushAllocation(
        context.allocator,
        vk_uniform_buffer_model_allocation,
        0,
        model_stride * model_count
    );
    vkResetCommandBuffer(fd.command_buffer, 0);

    const VkCommandBufferBeginInfo command_buffer_begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(fd.command_buffer, &command_buffer_begin);

    // Предыдущий кадр читал карту во fragment shader, теперь будем писать depth.
    VkImageMemoryBarrier shadow_barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = shadow_initialized ? VkAccessFlags(VK_ACCESS_SHADER_READ_BIT) : 0u,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .oldLayout = shadow_initialized ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = shadow_image,
        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1},
    };
    const VkPipelineStageFlags depth_stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(fd.command_buffer, shadow_initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT :
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, depth_stages, 0, 0, nullptr, 0, nullptr, 1, &shadow_barrier);
    const VkRenderingAttachmentInfo shadow_attachment{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = shadow_view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.depthStencil = {1.0f, 0}},
    };
    const VkRenderingInfo shadow_rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = {shadow_size, shadow_size}},
        .layerCount = 1,
        .colorAttachmentCount = 0,
        .pDepthAttachment = &shadow_attachment,
    };
    vkCmdBeginRendering(fd.command_buffer, &shadow_rendering);
    const VkViewport shadow_viewport{0, 0, float(shadow_size), float(shadow_size), 0, 1};
    const VkRect2D shadow_scissor{{0, 0}, {shadow_size, shadow_size}};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &shadow_viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &shadow_scissor);
    vkCmdSetDepthBias(fd.command_buffer, shadow_bias_constant, 0.0f, shadow_bias_slope);
    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shadow_pipeline);
    drawScene(fd.command_buffer, true);
    vkCmdEndRendering(fd.command_buffer);

    // Записанная глубина должна быть видна основному fragment shader.
    shadow_barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    shadow_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    shadow_barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    shadow_barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(fd.command_buffer, depth_stages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &shadow_barrier);
    shadow_initialized = true;

    const VkClearValue clear_values[] = {
        { .color = { .float32 = { 0.1f, 0.1f, 0.1f, 1.0f } } },
        { .depthStencil = { 1.0f, 0 } },
    };

    const VkRenderPassBeginInfo render_pass_begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = context.render_pass,
        .framebuffer = fd.framebuffer,
        .renderArea = { .extent = context.swapchain_extent },
        .clearValueCount =
            sizeof(clear_values) / sizeof(clear_values[0]),
        .pClearValues = clear_values,
    };

    vkCmdBeginRenderPass(fd.command_buffer, &render_pass_begin, VK_SUBPASS_CONTENTS_INLINE);

    const VkViewport viewport = {
     .x = 0.0f,
     .y = 0.0f,
     .width =
         static_cast<float>(context.swapchain_extent.width),
     .height =
         static_cast<float>(context.swapchain_extent.height),
     .minDepth = 0.0f,
     .maxDepth = 1.0f,
    };

    const VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = context.swapchain_extent,
    };

    vkCmdSetViewport(
        fd.command_buffer,
        0,
        1,
        &viewport
    );

    vkCmdSetScissor(
        fd.command_buffer,
        0,
        1,
        &scissor
    );

    vkCmdBindPipeline(
        fd.command_buffer,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        vk_pipeline
    );

    drawScene(fd.command_buffer, false);

    vkCmdEndRenderPass(fd.command_buffer);

    vkEndCommandBuffer(fd.command_buffer);
}

} // namespace application
