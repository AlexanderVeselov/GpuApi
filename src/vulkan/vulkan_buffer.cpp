#include "vulkan_buffer.hpp"

#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"

namespace gpu
{
static VkBufferUsageFlags ToVkBufferUsage(BufferFlags flags)
{
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT
        | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
        | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

    if (HasFlag(flags, BufferFlags::kConstant))
    {
        usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    }

    if (HasFlag(flags, BufferFlags::kShaderResource))
    {
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }

    if (HasFlag(flags, BufferFlags::kStorage))
    {
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }

    if (HasFlag(flags, BufferFlags::kAccelerationStructureBuildInput))
    {
        usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    }

    if (HasFlag(flags, BufferFlags::kAccelerationStructureStorage))
    {
        usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }

    return usage;
}

VulkanBuffer::VulkanBuffer(VulkanDevice& device, uint64_t size, uint32_t stride, BufferFlags flags)
    : Buffer(size), device_(device), flags_(flags), stride_(stride)
{
    THROW_IF(size_ == 0, "VulkanBuffer: size must be greater than zero");
    THROW_IF(stride_ == 0, "VulkanBuffer: stride must be greater than zero");
    THROW_IF((size_ % stride_) != 0, "VulkanBuffer: size must be divisible by stride");
    THROW_IF((HasFlag(flags, BufferFlags::kAccelerationStructureBuildInput)
                 || HasFlag(flags, BufferFlags::kAccelerationStructureStorage))
            && !device_.SupportsRayQuery(),
        "Vulkan acceleration-structure buffers require ray query support");
    CreateBufferResource();
}

VulkanBuffer::~VulkanBuffer()
{
    device_.WaitIdle();
    ReleaseDescriptors();
    DestroyBufferResource();
}

void VulkanBuffer::Resize(uint64_t new_size)
{
    THROW_IF(new_size == 0, "VulkanBuffer::Resize: size must be greater than zero");
    THROW_IF((new_size % stride_) != 0, "VulkanBuffer::Resize: size must be divisible by stride");
    THROW_IF(mapped_, "VulkanBuffer::Resize: buffer must not be resized while mapped");
    if (new_size == size_)
    {
        return;
    }

    device_.WaitIdle();
    DestroyBufferResource();
    size_ = new_size;
    CreateBufferResource();
    RefreshDescriptors();
}

void* VulkanBuffer::Map()
{
    THROW_IF(!HasFlag(flags_, BufferFlags::kCpuAccess), "Vulkan buffer is not CPU-accessible");
    THROW_IF(mapped_, "Vulkan buffer is already mapped");

    mapped_ = true;
    return allocation_.mapped;
}

void VulkanBuffer::Unmap()
{
    THROW_IF(!mapped_, "Vulkan buffer is not mapped");

    mapped_ = false;
}

uint64_t VulkanBuffer::GetGpuAddress() const
{
    VkBufferDeviceAddressInfo address_info{};
    address_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    address_info.buffer = buffer_;
    return vkGetBufferDeviceAddress(device_.GetDevice(), &address_info);
}

void VulkanBuffer::CreateBufferResource()
{
    VkBufferCreateInfo buffer_create_info{};
    buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_create_info.size = size_;
    buffer_create_info.usage = ToVkBufferUsage(flags_);
    buffer_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkDevice logical_device = device_.GetDevice();
    VkResult status = vkCreateBuffer(logical_device, &buffer_create_info, nullptr, &buffer_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan buffer");

    VkMemoryRequirements memory_requirements{};
    vkGetBufferMemoryRequirements(logical_device, buffer_, &memory_requirements);

    VkMemoryPropertyFlags memory_flags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (HasFlag(flags_, BufferFlags::kCpuAccess))
    {
        memory_flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }

    allocation_ = device_.GetMemoryManager().Allocate(memory_requirements, memory_flags, true);

    status = vkBindBufferMemory(logical_device, buffer_, allocation_.memory, allocation_.offset);
    VK_THROW_IF_FAILED(status, "Failed to bind Vulkan buffer memory");
}

void VulkanBuffer::DestroyBufferResource()
{
    VkDevice logical_device = device_.GetDevice();

    if (buffer_ != VK_NULL_HANDLE)
    {
        vkDestroyBuffer(logical_device, buffer_, nullptr);
        buffer_ = VK_NULL_HANDLE;
    }

    device_.GetMemoryManager().Free(allocation_);
}

}  // namespace gpu
