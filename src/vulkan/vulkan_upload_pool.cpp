#include "vulkan_upload_pool.hpp"

#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"

namespace gpu
{
VulkanUploadBuffer::VulkanUploadBuffer(VulkanDevice& device, VkDeviceSize size) : device_(device)
{
    VkBufferCreateInfo create_info{};
    create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    create_info.size = size;
    create_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult status = vkCreateBuffer(device_.GetDevice(), &create_info, nullptr, &buffer_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan upload buffer");

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_.GetDevice(), buffer_, &requirements);
    allocation_ = device_.GetMemoryManager().Allocate(requirements,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    status = vkBindBufferMemory(device_.GetDevice(), buffer_, allocation_.memory, allocation_.offset);
    VK_THROW_IF_FAILED(status, "Failed to bind Vulkan upload buffer memory");
}

VulkanUploadBuffer::~VulkanUploadBuffer()
{
    vkDestroyBuffer(device_.GetDevice(), buffer_, nullptr);
    device_.GetMemoryManager().Free(allocation_);
}

std::unique_ptr<VulkanUploadPool> CreateVulkanUploadPool(VulkanDevice& device)
{
    auto create_page = [&device]
    {
        auto page = std::make_unique<VulkanUploadPool::Page>();
        page->resource = std::make_unique<VulkanUploadBuffer>(device, VulkanUploadPool::kPageSize);
        page->data = page->resource->GetData();
        return page;
    };
    return std::make_unique<VulkanUploadPool>(create_page);
}

}  // namespace gpu
