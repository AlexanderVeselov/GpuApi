#pragma once

#include "gpu_buffer.hpp"
#include "vulkan_descriptor_resource.hpp"
#include "vulkan_memory_manager.hpp"

#include <vulkan/vulkan.h>


namespace gpu
{
class VulkanDevice;

class VulkanBuffer final
    : public Buffer
    , public VulkanDescriptorResource
{
public:
    VulkanBuffer(VulkanDevice& device, uint64_t size, uint32_t stride, BufferFlags flags);
    ~VulkanBuffer() override;

    VkBuffer GetBuffer() const { return buffer_; }
    uint32_t GetStride() const { return stride_; }
    BufferFlags GetFlags() const { return flags_; }
    uint64_t GetGpuAddress() const override;

    void Resize(uint64_t new_size) override;
    void* Map() override;
    void Unmap() override;

private:
    void CreateBufferResource();
    void DestroyBufferResource();

private:
    VulkanDevice& device_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VulkanAllocation allocation_;
    BufferFlags flags_ = BufferFlags::kNone;
    uint32_t stride_ = 0;
    bool mapped_ = false;
};

}  // namespace gpu
