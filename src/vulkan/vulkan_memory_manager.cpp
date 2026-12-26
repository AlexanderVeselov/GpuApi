#include "vulkan_memory_manager.hpp"

#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"

#include <algorithm>

namespace gpu
{
namespace
{
constexpr VkDeviceSize kDeviceBlockSize = 64ull << 20;
/// Host-visible blocks stay mapped and take address space.
constexpr VkDeviceSize kHostBlockSize = 16ull << 20;

VkDeviceSize AlignUp(VkDeviceSize value, VkDeviceSize alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}
}  // namespace

struct VulkanMemoryBlock
{
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    uint32_t memory_type_index = 0;
    bool linear = false;
    uint8_t* mapped = nullptr;
    /// Offset to size of the unused ranges. Neighbors are merged.
    std::map<VkDeviceSize, VkDeviceSize> free_ranges;

    bool IsUnused() const { return free_ranges.size() == 1 && free_ranges.begin()->second == size; }

    bool Allocate(VkMemoryRequirements const& requirements, VulkanAllocation& allocation)
    {
        for (auto it = free_ranges.begin(); it != free_ranges.end(); ++it)
        {
            VkDeviceSize const begin = it->first;
            VkDeviceSize const end = begin + it->second;
            VkDeviceSize const offset = AlignUp(begin, requirements.alignment);
            if (offset + requirements.size > end)
            {
                continue;
            }

            free_ranges.erase(it);
            if (offset > begin)
            {
                free_ranges[begin] = offset - begin;
            }
            if (offset + requirements.size < end)
            {
                free_ranges[offset + requirements.size] = end - offset - requirements.size;
            }
            allocation = {this, memory, offset, requirements.size, mapped ? mapped + offset : nullptr};
            return true;
        }

        return false;
    }

    void Free(VkDeviceSize offset, VkDeviceSize range_size)
    {
        auto it = free_ranges.emplace(offset, range_size).first;
        auto next = std::next(it);
        if (next != free_ranges.end() && it->first + it->second == next->first)
        {
            it->second += next->second;
            free_ranges.erase(next);
        }
        if (it != free_ranges.begin())
        {
            auto previous = std::prev(it);
            if (previous->first + previous->second == it->first)
            {
                previous->second += it->second;
                free_ranges.erase(it);
            }
        }
    }
};

VulkanMemoryManager::VulkanMemoryManager(VulkanDevice& device) : device_(device) {}

VulkanMemoryManager::~VulkanMemoryManager()
{
    for (std::unique_ptr<VulkanMemoryBlock> const& block : blocks_)
    {
        vkFreeMemory(device_.GetDevice(), block->memory, nullptr);
    }
}

VulkanAllocation VulkanMemoryManager::Allocate(VkMemoryRequirements const& requirements,
    VkMemoryPropertyFlags properties, bool linear)
{
    uint32_t const memory_type_index = FindMemoryTypeIndex(requirements.memoryTypeBits, properties);
    bool const host_visible = (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
    VkDeviceSize const block_size = host_visible ? kHostBlockSize : kDeviceBlockSize;

    VulkanAllocation allocation;
    // Large resources get a block of their own.
    if (requirements.size <= block_size / 2)
    {
        for (std::unique_ptr<VulkanMemoryBlock> const& block : blocks_)
        {
            if (block->memory_type_index == memory_type_index && block->linear == linear
                && block->Allocate(requirements, allocation))
            {
                return allocation;
            }
        }
    }

    VulkanMemoryBlock& block = CreateBlock(requirements.size <= block_size / 2 ? block_size : requirements.size,
        memory_type_index, host_visible, linear);
    block.Allocate(requirements, allocation);
    return allocation;
}

void VulkanMemoryManager::Free(VulkanAllocation& allocation)
{
    if (!allocation.block)
    {
        return;
    }

    VulkanMemoryBlock& block = *allocation.block;
    block.Free(allocation.offset, allocation.size);
    allocation = {};
    if (!block.IsUnused())
    {
        return;
    }

    // Keep one unused block of a kind for the next allocation.
    bool const is_large = block.size != (block.mapped ? kHostBlockSize : kDeviceBlockSize);
    bool const has_other = std::any_of(blocks_.begin(), blocks_.end(),
        [&block](std::unique_ptr<VulkanMemoryBlock> const& other)
        {
            return other.get() != &block && other->memory_type_index == block.memory_type_index
                && other->linear == block.linear && other->IsUnused();
        });
    if (is_large || has_other)
    {
        DestroyBlock(block);
    }
}

uint32_t VulkanMemoryManager::FindMemoryTypeIndex(uint32_t memory_type_bits, VkMemoryPropertyFlags properties) const
{
    VkPhysicalDeviceMemoryProperties memory_properties{};
    vkGetPhysicalDeviceMemoryProperties(device_.GetPhysicalDevice(), &memory_properties);

    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
    {
        bool supported = (memory_type_bits & (1u << i)) != 0;
        bool has_properties = (memory_properties.memoryTypes[i].propertyFlags & properties) == properties;

        if (supported && has_properties)
        {
            return i;
        }
    }

    throw std::runtime_error("Failed to find suitable Vulkan memory type");
}

VulkanMemoryBlock& VulkanMemoryManager::CreateBlock(VkDeviceSize size, uint32_t memory_type_index, bool host_visible,
    bool linear)
{
    auto block = std::make_unique<VulkanMemoryBlock>();
    block->size = size;
    block->memory_type_index = memory_type_index;
    block->linear = linear;
    block->free_ranges[0] = size;

    VkMemoryAllocateFlagsInfo flags_info{};
    flags_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

    VkMemoryAllocateInfo allocate_info{};
    allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate_info.pNext = linear ? &flags_info : nullptr;
    allocate_info.allocationSize = size;
    allocate_info.memoryTypeIndex = memory_type_index;
    VkResult status = vkAllocateMemory(device_.GetDevice(), &allocate_info, nullptr, &block->memory);
    VK_THROW_IF_FAILED(status, "Failed to allocate Vulkan memory");

    if (host_visible)
    {
        void* mapped = nullptr;
        status = vkMapMemory(device_.GetDevice(), block->memory, 0, VK_WHOLE_SIZE, 0, &mapped);
        if (status != VK_SUCCESS)
        {
            vkFreeMemory(device_.GetDevice(), block->memory, nullptr);
        }
        VK_THROW_IF_FAILED(status, "Failed to map Vulkan memory");
        block->mapped = static_cast<uint8_t*>(mapped);
    }

    blocks_.push_back(std::move(block));
    return *blocks_.back();
}

void VulkanMemoryManager::DestroyBlock(VulkanMemoryBlock& block)
{
    vkFreeMemory(device_.GetDevice(), block.memory, nullptr);
    blocks_.erase(std::find_if(blocks_.begin(), blocks_.end(),
        [&block](std::unique_ptr<VulkanMemoryBlock> const& other) { return other.get() == &block; }));
}

}  // namespace gpu
