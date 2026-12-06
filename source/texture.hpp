#pragma once

#include "graphics_internal.hpp"

struct Texture {
    VkImage image{};
    VmaAllocation memory{};
    VkImageView view{};

    bool load(const wchar_t* filename);
    void destroy();
};

bool uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage,
                  VkBuffer& buffer, VmaAllocation& memory);
