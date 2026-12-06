#include "texture.hpp"

#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstring>
#include <vector>

using graphics::internal::context;
using Microsoft::WRL::ComPtr;

namespace {

template<class RecordCommands>
bool upload(const void* data, VkDeviceSize size, RecordCommands record)
{
    VkBuffer staging{};
    VmaAllocation memory{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VmaAllocationInfo mapped{};
    const VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
    };
    const VmaAllocationCreateInfo allocation_info{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                 VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    if (vmaCreateBuffer(context.allocator, &buffer_info, &allocation_info,
                        &staging, &memory, &mapped) != VK_SUCCESS) {
        return false;
    }

    std::memcpy(mapped.pMappedData, data, static_cast<size_t>(size));
    const VkCommandPoolCreateInfo pool_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex = context.graphics_queue_index,
    };

    bool ok = false;
    if (vmaFlushAllocation(context.allocator, memory, 0, size) == VK_SUCCESS &&
        vkCreateCommandPool(context.device, &pool_info, nullptr, &pool) == VK_SUCCESS) {
        const VkCommandBufferAllocateInfo allocate_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        const VkCommandBufferBeginInfo begin_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        if (vkAllocateCommandBuffers(context.device, &allocate_info, &cmd) == VK_SUCCESS &&
            vkBeginCommandBuffer(cmd, &begin_info) == VK_SUCCESS) {
            record(cmd, staging);
            const VkSubmitInfo submit_info{
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .commandBufferCount = 1,
                .pCommandBuffers = &cmd,
            };
            ok = vkEndCommandBuffer(cmd) == VK_SUCCESS &&
                 vkQueueSubmit(context.graphics_queue, 1, &submit_info, VK_NULL_HANDLE) == VK_SUCCESS &&
                 vkQueueWaitIdle(context.graphics_queue) == VK_SUCCESS;
        }
        vkDestroyCommandPool(context.device, pool, nullptr);
    }
    vmaDestroyBuffer(context.allocator, staging, memory);
    return ok;
}

bool readImage(const wchar_t* filename, UINT& width, UINT& height,
               std::vector<unsigned char>& pixels)
{
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) {
        return false;
    }
    struct ComCleanup {
        HRESULT result;
        ~ComCleanup() { if (SUCCEEDED(result)) CoUninitialize(); }
    } cleanup{initialized};

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> rgba;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->CreateDecoderFromFilename(filename, nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(factory->CreateFormatConverter(&rgba)) ||
        FAILED(rgba->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                                WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(rgba->GetSize(&width, &height)) ||
        width == 0 || height == 0 || width > 8192 || height > 8192) {
        return false;
    }
    const UINT stride = width * 4;
    pixels.resize(stride * height);
    return SUCCEEDED(rgba->CopyPixels(nullptr, stride, stride * height, pixels.data()));
}

} // namespace

bool uploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage,
                  VkBuffer& buffer, VmaAllocation& memory)
{
    const VkBufferCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    };
    const VmaAllocationCreateInfo allocation{
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
        .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
    };
    if (vmaCreateBuffer(context.allocator, &info, &allocation, &buffer, &memory, nullptr) != VK_SUCCESS) {
        return false;
    }
    return upload(data, size, [&](VkCommandBuffer cmd, VkBuffer staging) {
        const VkBufferCopy copy{.size = size};
        vkCmdCopyBuffer(cmd, staging, buffer, 1, &copy);
        const VkMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT,
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
    });
}

bool Texture::load(const wchar_t* filename)
{
    UINT width{}, height{};
    std::vector<unsigned char> pixels;
    if (!readImage(filename, width, height, pixels)) {
        return false;
    }

    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_SRGB,
        .extent = {width, height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    const VmaAllocationCreateInfo allocation{
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
        .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
    };
    if (vmaCreateImage(context.allocator, &image_info, &allocation, &image, &memory, nullptr) != VK_SUCCESS) {
        return false;
    }
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (!upload(pixels.data(), pixels.size(), [&](VkCommandBuffer cmd, VkBuffer staging) {
        VkImageMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = range,
        };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
        const VkBufferImageCopy copy{
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {width, height, 1},
        };
        vkCmdCopyBufferToImage(cmd, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    })) {
        return false;
    }

    const VkImageViewCreateInfo view_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = image_info.format,
        .subresourceRange = range,
    };
    return vkCreateImageView(context.device, &view_info, nullptr, &view) == VK_SUCCESS;
}

void Texture::destroy()
{
    if (view) vkDestroyImageView(context.device, view, nullptr);
    if (image) vmaDestroyImage(context.allocator, image, memory);
    *this = {};
}
