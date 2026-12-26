#include "vulkan_acceleration_structure.hpp"

#include "vulkan_device.hpp"

namespace gpu
{

VulkanAccelerationStructure::VulkanAccelerationStructure(VulkanDevice& device, AccelerationStructureType type,
    BufferPtr storage_buffer, uint64_t build_scratch_size, VkAccelerationStructureKHR handle, uint64_t device_address)
    : AccelerationStructure(type, std::move(storage_buffer), build_scratch_size)
    , device_(device)
    , handle_(handle)
    , device_address_(device_address)
{
}

VulkanAccelerationStructure::~VulkanAccelerationStructure()
{
    device_.WaitIdle();
    ReleaseDescriptors();

    if (handle_ != VK_NULL_HANDLE)
    {
        auto vk_destroy_acceleration_structure = reinterpret_cast<
            PFN_vkDestroyAccelerationStructureKHR>(vkGetDeviceProcAddr(device_.GetDevice(),
            "vkDestroyAccelerationStructureKHR"));
        if (vk_destroy_acceleration_structure)
        {
            vk_destroy_acceleration_structure(device_.GetDevice(), handle_, nullptr);
        }
    }
}

}  // namespace gpu
