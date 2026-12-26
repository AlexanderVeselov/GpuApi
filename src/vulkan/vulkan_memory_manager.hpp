#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace gpu
{
class VulkanDevice;

struct VulkanMemoryBlock;

/// A range of a memory block.
struct VulkanAllocation
{
    VulkanMemoryBlock* block = nullptr;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    /// The range in host memory, for host-visible memory.
    uint8_t* mapped = nullptr;
};

/// Suballocates device memory. Drivers limit the number of allocations, often to 4096.
class VulkanMemoryManager
{
public:
    explicit VulkanMemoryManager(VulkanDevice& device);
    ~VulkanMemoryManager();
    VulkanMemoryManager(VulkanMemoryManager const&) = delete;
    VulkanMemoryManager& operator=(VulkanMemoryManager const&) = delete;

    /// linear: for buffers, which do not share blocks with images.
    VulkanAllocation Allocate(VkMemoryRequirements const& requirements, VkMemoryPropertyFlags properties, bool linear);
    void Free(VulkanAllocation& allocation);

private:
    uint32_t FindMemoryTypeIndex(uint32_t memory_type_bits, VkMemoryPropertyFlags properties) const;
    VulkanMemoryBlock& CreateBlock(VkDeviceSize size, uint32_t memory_type_index, bool host_visible, bool linear);
    void DestroyBlock(VulkanMemoryBlock& block);

private:
    VulkanDevice& device_;
    std::vector<std::unique_ptr<VulkanMemoryBlock>> blocks_;
};

}  // namespace gpu
