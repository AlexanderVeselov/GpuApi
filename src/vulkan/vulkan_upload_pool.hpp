#pragma once

#include "../common/upload_pool.hpp"
#include "vulkan_memory_manager.hpp"

#include <vulkan/vulkan.h>

namespace gpu
{
class VulkanDevice;

/// A mapped transfer source.
class VulkanUploadBuffer
{
public:
    VulkanUploadBuffer(VulkanDevice& device, VkDeviceSize size);
    ~VulkanUploadBuffer();
    VulkanUploadBuffer(VulkanUploadBuffer const&) = delete;
    VulkanUploadBuffer& operator=(VulkanUploadBuffer const&) = delete;

    VkBuffer GetBuffer() const { return buffer_; }
    uint8_t* GetData() const { return allocation_.mapped; }

private:
    VulkanDevice& device_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VulkanAllocation allocation_;
};

using VulkanUploadPool = UploadPool<std::unique_ptr<VulkanUploadBuffer>>;

std::unique_ptr<VulkanUploadPool> CreateVulkanUploadPool(VulkanDevice& device);

}  // namespace gpu
