#include "vulkan_device.hpp"

#include "vulkan_acceleration_structure.hpp"
#include "vulkan_api.hpp"
#include "vulkan_buffer.hpp"
#include "vulkan_exception.hpp"
#include "vulkan_image.hpp"
#include "vulkan_imgui_renderer.hpp"
#include "vulkan_pipeline.hpp"
#include "vulkan_queue.hpp"
#include "vulkan_sampler.hpp"
#include "vulkan_swapchain.hpp"
#include "vulkan_upload_pool.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace gpu
{
namespace
{
VkAccelerationStructureGeometryKHR ToVkGeometryDesc(AccelerationStructureGeometryDesc const& geometry)
{
    if (!geometry.vertex_buffer || !geometry.index_buffer)
    {
        throw std::runtime_error("VulkanDevice: acceleration-structure geometry buffers must not be null");
    }
    if (geometry.vertex_count == 0 || geometry.index_count == 0 || geometry.index_count % 3 != 0)
    {
        throw std::runtime_error("VulkanDevice: acceleration-structure geometry must contain indexed triangles");
    }

    VkAccelerationStructureGeometryKHR desc{};
    desc.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    desc.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    desc.flags = geometry.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    desc.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    desc.geometry.triangles.vertexFormat = ToVkFormat(geometry.vertex_format);
    desc.geometry.triangles.vertexData.deviceAddress = geometry.vertex_buffer->GetGpuAddress() + geometry.vertex_offset;
    desc.geometry.triangles.vertexStride = geometry.vertex_stride;
    desc.geometry.triangles.maxVertex = geometry.vertex_count - 1;
    desc.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
    desc.geometry.triangles.indexData.deviceAddress = geometry.index_buffer->GetGpuAddress() + geometry.index_offset;
    return desc;
}

VkAccelerationStructureGeometryKHR CreateTopLevelGeometryDesc()
{
    VkAccelerationStructureGeometryKHR desc{};
    desc.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    desc.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    desc.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    desc.geometry.instances.arrayOfPointers = VK_FALSE;
    return desc;
}

/// The feature structures of a device, chained in core.
struct DeviceFeatures
{
    DeviceFeatures(bool has_ray_query_extensions, bool has_robustness2)
    {
        core.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        core.pNext = &vulkan11;
        vulkan11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        vulkan11.pNext = &vulkan12;
        vulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        vulkan12.pNext = &vulkan13;
        vulkan13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        acceleration_structure.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        ray_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        robustness2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT;

        void** next = &vulkan13.pNext;
        if (has_ray_query_extensions)
        {
            *next = &acceleration_structure;
            acceleration_structure.pNext = &ray_query;
            next = &ray_query.pNext;
        }
        if (has_robustness2)
        {
            *next = &robustness2;
        }
    }
    DeviceFeatures(DeviceFeatures const&) = delete;
    DeviceFeatures& operator=(DeviceFeatures const&) = delete;

    VkPhysicalDeviceFeatures2 core{};
    VkPhysicalDeviceVulkan11Features vulkan11{};
    VkPhysicalDeviceVulkan12Features vulkan12{};
    VkPhysicalDeviceVulkan13Features vulkan13{};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration_structure{};
    VkPhysicalDeviceRayQueryFeaturesKHR ray_query{};
    VkPhysicalDeviceRobustness2FeaturesEXT robustness2{};
};

/// Turns on what Direct3D 12 shaders may use without asking, as far as the device supports it.
void EnableFeatures(DeviceFeatures const& supported, DeviceFeatures& enabled)
{
    for (auto feature : {&VkPhysicalDeviceFeatures::robustBufferAccess, &VkPhysicalDeviceFeatures::imageCubeArray,
             &VkPhysicalDeviceFeatures::independentBlend, &VkPhysicalDeviceFeatures::samplerAnisotropy,
             &VkPhysicalDeviceFeatures::textureCompressionBC,
             &VkPhysicalDeviceFeatures::vertexPipelineStoresAndAtomics,
             &VkPhysicalDeviceFeatures::fragmentStoresAndAtomics,
             &VkPhysicalDeviceFeatures::shaderImageGatherExtended,
             &VkPhysicalDeviceFeatures::shaderStorageImageExtendedFormats,
             &VkPhysicalDeviceFeatures::shaderStorageImageReadWithoutFormat,
             &VkPhysicalDeviceFeatures::shaderStorageImageWriteWithoutFormat,
             &VkPhysicalDeviceFeatures::shaderUniformBufferArrayDynamicIndexing,
             &VkPhysicalDeviceFeatures::shaderSampledImageArrayDynamicIndexing,
             &VkPhysicalDeviceFeatures::shaderStorageBufferArrayDynamicIndexing,
             &VkPhysicalDeviceFeatures::shaderStorageImageArrayDynamicIndexing,
             &VkPhysicalDeviceFeatures::shaderClipDistance, &VkPhysicalDeviceFeatures::shaderCullDistance,
             &VkPhysicalDeviceFeatures::shaderFloat64, &VkPhysicalDeviceFeatures::shaderInt64})
    {
        enabled.core.features.*feature = supported.core.features.*feature;
    }

    enabled.vulkan11.shaderDrawParameters = supported.vulkan11.shaderDrawParameters;

    for (auto feature : {&VkPhysicalDeviceVulkan12Features::descriptorIndexing,
             &VkPhysicalDeviceVulkan12Features::shaderUniformBufferArrayNonUniformIndexing,
             &VkPhysicalDeviceVulkan12Features::shaderSampledImageArrayNonUniformIndexing,
             &VkPhysicalDeviceVulkan12Features::shaderStorageBufferArrayNonUniformIndexing,
             &VkPhysicalDeviceVulkan12Features::shaderStorageImageArrayNonUniformIndexing,
             &VkPhysicalDeviceVulkan12Features::descriptorBindingPartiallyBound,
             &VkPhysicalDeviceVulkan12Features::runtimeDescriptorArray,
             &VkPhysicalDeviceVulkan12Features::scalarBlockLayout,
             &VkPhysicalDeviceVulkan12Features::separateDepthStencilLayouts,
             &VkPhysicalDeviceVulkan12Features::timelineSemaphore,
             &VkPhysicalDeviceVulkan12Features::bufferDeviceAddress})
    {
        enabled.vulkan12.*feature = supported.vulkan12.*feature;
    }

    enabled.vulkan13.robustImageAccess = supported.vulkan13.robustImageAccess;
    enabled.vulkan13.shaderDemoteToHelperInvocation = supported.vulkan13.shaderDemoteToHelperInvocation;
    enabled.vulkan13.dynamicRendering = supported.vulkan13.dynamicRendering;
    enabled.acceleration_structure.accelerationStructure = supported.acceleration_structure.accelerationStructure;
    enabled.ray_query.rayQuery = supported.ray_query.rayQuery;
    enabled.robustness2.robustBufferAccess2 = supported.robustness2.robustBufferAccess2;
}
}  // namespace

VulkanDevice::VulkanDevice(VulkanApi& api, VkPhysicalDevice physical_device)
    : api_(api), physical_device_(physical_device)
{
    FindQueueFamilyIndices();
    CreateLogicalDevice();

    memory_manager_ = std::make_unique<VulkanMemoryManager>(*this);
    upload_pool_ = CreateVulkanUploadPool(*this);
    graphics_queue_ = std::make_unique<VulkanQueue>(*this, graphics_queue_family_index_);
    compute_queue_ = std::make_unique<VulkanQueue>(*this, compute_queue_family_index_);
    transfer_queue_ = std::make_unique<VulkanQueue>(*this, transfer_queue_family_index_);
}

VulkanDevice::~VulkanDevice()
{
    WaitIdle();
    ClearSamplerCache();
    graphics_queue_.reset();
    compute_queue_.reset();
    transfer_queue_.reset();
    // The queues' command buffers return their pages to the pool.
    upload_pool_.reset();
    memory_manager_.reset();

    if (device_ != VK_NULL_HANDLE)
    {
        vkDestroyDevice(device_, nullptr);
    }
}

void VulkanDevice::FindQueueFamilyIndices()
{
    uint32_t queue_family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &queue_family_count, nullptr);

    std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &queue_family_count, queue_families.data());

    for (uint32_t i = 0; i < queue_family_count; ++i)
    {
        VkQueueFlags flags = queue_families[i].queueFlags;

        if (graphics_queue_family_index_ == UINT32_MAX && (flags & VK_QUEUE_GRAPHICS_BIT) != 0)
        {
            graphics_queue_family_index_ = i;
        }

        if (compute_queue_family_index_ == UINT32_MAX && (flags & VK_QUEUE_COMPUTE_BIT) != 0)
        {
            compute_queue_family_index_ = i;
        }

        if (transfer_queue_family_index_ == UINT32_MAX && (flags & VK_QUEUE_TRANSFER_BIT) != 0)
        {
            transfer_queue_family_index_ = i;
        }
    }

    THROW_IF(graphics_queue_family_index_ == UINT32_MAX, "No Vulkan graphics queue family");
    THROW_IF(compute_queue_family_index_ == UINT32_MAX, "No Vulkan compute queue family");
    THROW_IF(transfer_queue_family_index_ == UINT32_MAX, "No Vulkan transfer queue family");
}

bool VulkanDevice::HasExtensions(std::vector<char const*> const& names) const
{
    uint32_t extension_count = 0;
    VkResult status = vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &extension_count, nullptr);
    VK_THROW_IF_FAILED(status, "Failed to enumerate Vulkan device extensions");

    std::vector<VkExtensionProperties> extensions(extension_count);
    status = vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &extension_count, extensions.data());
    VK_THROW_IF_FAILED(status, "Failed to enumerate Vulkan device extensions");

    return std::all_of(names.begin(), names.end(),
        [&extensions](char const* name)
        {
            return std::any_of(extensions.begin(), extensions.end(),
                [name](VkExtensionProperties const& extension) { return std::strcmp(extension.extensionName, name) == 0; });
        });
}

void VulkanDevice::CreateLogicalDevice()
{
    std::array<uint32_t, 3> raw_indices = {
        graphics_queue_family_index_,
        compute_queue_family_index_,
        transfer_queue_family_index_,
    };

    std::vector<uint32_t> queue_family_indices;
    for (uint32_t index : raw_indices)
    {
        if (std::find(queue_family_indices.begin(), queue_family_indices.end(), index) == queue_family_indices.end())
        {
            queue_family_indices.push_back(index);
        }
    }

    float queue_priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> queue_create_infos;
    queue_create_infos.reserve(queue_family_indices.size());

    for (uint32_t queue_family_index : queue_family_indices)
    {
        VkDeviceQueueCreateInfo queue_create_info{};
        queue_create_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_create_info.queueFamilyIndex = queue_family_index;
        queue_create_info.queueCount = 1;
        queue_create_info.pQueuePriorities = &queue_priority;
        queue_create_infos.push_back(queue_create_info);
    }

    std::vector<char const*> const ray_query_extensions = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
    bool const has_ray_query_extensions = HasExtensions(ray_query_extensions);
    bool const has_robustness2 = HasExtensions({VK_EXT_ROBUSTNESS_2_EXTENSION_NAME});

    DeviceFeatures supported_features(has_ray_query_extensions, has_robustness2);
    vkGetPhysicalDeviceFeatures2(physical_device_, &supported_features.core);
    DeviceFeatures enabled_features(has_ray_query_extensions, has_robustness2);
    EnableFeatures(supported_features, enabled_features);

    ray_query_supported_ = enabled_features.acceleration_structure.accelerationStructure == VK_TRUE
        && enabled_features.ray_query.rayQuery == VK_TRUE;
    partially_bound_supported_ = enabled_features.vulkan12.descriptorBindingPartiallyBound == VK_TRUE;

    VkPhysicalDeviceProperties physical_device_properties{};
    vkGetPhysicalDeviceProperties(physical_device_, &physical_device_properties);
    sampler_anisotropy_supported_ = enabled_features.core.features.samplerAnisotropy == VK_TRUE;
    max_sampler_anisotropy_ = sampler_anisotropy_supported_
        ? physical_device_properties.limits.maxSamplerAnisotropy
        : 1.0f;

    std::vector<char const*> extensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    };
    if (has_ray_query_extensions)
    {
        extensions.insert(extensions.end(), ray_query_extensions.begin(), ray_query_extensions.end());
    }
    if (has_robustness2)
    {
        extensions.push_back(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
    }

    VkDeviceCreateInfo device_create_info{};
    device_create_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_create_info.pNext = &enabled_features.core;
    device_create_info.queueCreateInfoCount = static_cast<uint32_t>(queue_create_infos.size());
    device_create_info.pQueueCreateInfos = queue_create_infos.data();
    device_create_info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    device_create_info.ppEnabledExtensionNames = extensions.data();

    VkResult status = vkCreateDevice(physical_device_, &device_create_info, nullptr, &device_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan device");
}

BufferPtr VulkanDevice::CreateBuffer(std::size_t size, std::uint32_t stride, BufferFlags flags)
{
    return std::make_shared<VulkanBuffer>(*this, size, stride, flags);
}

AccelerationStructurePtr VulkanDevice::CreateAccelerationStructure(AccelerationStructureType type, uint64_t size,
    uint64_t build_scratch_size)
{
    if (!SupportsRayQuery())
    {
        throw std::runtime_error("VulkanDevice::CreateAccelerationStructure: ray query is not supported");
    }
    if (size == 0)
    {
        throw std::runtime_error("VulkanDevice::CreateAccelerationStructure: size must be greater than zero");
    }

    BufferPtr storage_buffer = CreateBuffer(size, 1, BufferFlags::kAccelerationStructureStorage);
    auto* vulkan_buffer = dynamic_cast<VulkanBuffer*>(storage_buffer.get());
    THROW_IF(!vulkan_buffer, "VulkanDevice::CreateAccelerationStructure: storage buffer is not a Vulkan buffer");

    VkAccelerationStructureCreateInfoKHR create_info{};
    create_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    create_info.buffer = vulkan_buffer->GetBuffer();
    create_info.offset = 0;
    create_info.size = size;
    create_info.type = type == AccelerationStructureType::kBottomLevel ? VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR
                                                                       : VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

    auto vk_create_acceleration_structure = reinterpret_cast<
        PFN_vkCreateAccelerationStructureKHR>(vkGetDeviceProcAddr(device_, "vkCreateAccelerationStructureKHR"));
    THROW_IF(!vk_create_acceleration_structure,
        "VulkanDevice::CreateAccelerationStructure: vkCreateAccelerationStructureKHR is unavailable");

    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    VkResult status = vk_create_acceleration_structure(device_, &create_info, nullptr, &handle);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan acceleration structure");

    VkAccelerationStructureDeviceAddressInfoKHR address_info{};
    address_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    address_info.accelerationStructure = handle;

    auto vk_get_acceleration_structure_device_address = reinterpret_cast<
        PFN_vkGetAccelerationStructureDeviceAddressKHR>(vkGetDeviceProcAddr(device_,
        "vkGetAccelerationStructureDeviceAddressKHR"));
    THROW_IF(!vk_get_acceleration_structure_device_address,
        "VulkanDevice::CreateAccelerationStructure: vkGetAccelerationStructureDeviceAddressKHR is unavailable");

    uint64_t device_address = vk_get_acceleration_structure_device_address(device_, &address_info);
    return std::make_shared<VulkanAccelerationStructure>(*this, type, std::move(storage_buffer), build_scratch_size,
        handle, device_address);
}

AccelerationStructurePtr
VulkanDevice::CreateBottomLevelAccelerationStructure(std::vector<AccelerationStructureGeometryDesc> const& geometries)
{
    if (geometries.empty())
    {
        throw std::runtime_error("VulkanDevice::CreateBottomLevelAccelerationStructure: geometry list is empty");
    }

    std::vector<VkAccelerationStructureGeometryKHR> vk_geometries;
    std::vector<uint32_t> primitive_counts;
    vk_geometries.reserve(geometries.size());
    primitive_counts.reserve(geometries.size());
    for (AccelerationStructureGeometryDesc const& geometry : geometries)
    {
        vk_geometries.push_back(ToVkGeometryDesc(geometry));
        primitive_counts.push_back(geometry.index_count / 3);
    }

    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build_info.geometryCount = static_cast<uint32_t>(vk_geometries.size());
    build_info.pGeometries = vk_geometries.data();

    VkAccelerationStructureBuildSizesInfoKHR size_info{};
    size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;

    auto vk_get_build_sizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(vkGetDeviceProcAddr(device_,
        "vkGetAccelerationStructureBuildSizesKHR"));
    THROW_IF(!vk_get_build_sizes,
        "VulkanDevice::CreateBottomLevelAccelerationStructure: vkGetAccelerationStructureBuildSizesKHR is unavailable");

    vk_get_build_sizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build_info, primitive_counts.data(),
        &size_info);

    return CreateAccelerationStructure(AccelerationStructureType::kBottomLevel, size_info.accelerationStructureSize,
        size_info.buildScratchSize);
}

AccelerationStructurePtr VulkanDevice::CreateTopLevelAccelerationStructure(uint32_t instance_count)
{
    if (instance_count == 0)
    {
        throw std::runtime_error(
            "VulkanDevice::CreateTopLevelAccelerationStructure: instance count must be greater than zero");
    }

    VkAccelerationStructureGeometryKHR geometry = CreateTopLevelGeometryDesc();
    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build_info.geometryCount = 1;
    build_info.pGeometries = &geometry;

    VkAccelerationStructureBuildSizesInfoKHR size_info{};
    size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;

    auto vk_get_build_sizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(vkGetDeviceProcAddr(device_,
        "vkGetAccelerationStructureBuildSizesKHR"));
    THROW_IF(!vk_get_build_sizes,
        "VulkanDevice::CreateTopLevelAccelerationStructure: vkGetAccelerationStructureBuildSizesKHR is unavailable");

    vk_get_build_sizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build_info, &instance_count,
        &size_info);

    return CreateAccelerationStructure(AccelerationStructureType::kTopLevel, size_info.accelerationStructureSize,
        size_info.buildScratchSize);
}

ImagePtr VulkanDevice::CreateImage(uint32_t width, uint32_t height, ImageFormat format, ImageFlags flags,
    uint32_t mip_count, uint32_t array_size)
{
    return std::make_shared<VulkanImage>(*this, width, height, format, mip_count, array_size, flags);
}

SamplerPtr VulkanDevice::CreateSampler(SamplerDesc const& desc)
{
    return std::make_shared<VulkanSampler>(*this, desc);
}

Queue& VulkanDevice::GetQueue(QueueType queue_type)
{
    switch (queue_type)
    {
    case QueueType::kGraphics:
        return *graphics_queue_;
    case QueueType::kCompute:
        return *compute_queue_;
    case QueueType::kTransfer:
        return *transfer_queue_;
    default:
        throw std::runtime_error("Unsupported Vulkan queue type");
    }
}

GraphicsPipelinePtr VulkanDevice::CreateGraphicsPipeline(GraphicsPipelineDesc const& pipeline_desc)
{
    auto pipeline = std::make_unique<VulkanGraphicsPipeline>(*this, pipeline_desc);
    RegisterPipeline(pipeline.get());
    return pipeline;
}

ComputePipelinePtr VulkanDevice::CreateComputePipeline(char const* cs_filename, char const* root_constants_name)
{
    auto pipeline = std::make_unique<VulkanComputePipeline>(*this, cs_filename, root_constants_name);
    RegisterPipeline(pipeline.get());
    return pipeline;
}

void VulkanDevice::WaitIdle()
{
    if (graphics_queue_)
    {
        graphics_queue_->WaitIdle();
    }

    if (compute_queue_)
    {
        compute_queue_->WaitIdle();
    }

    if (transfer_queue_)
    {
        transfer_queue_->WaitIdle();
    }
}

SwapchainPtr VulkanDevice::CreateSwapchain(void* window_native_handle, std::uint32_t width, std::uint32_t height,
    std::uint32_t image_count)
{
    return std::make_unique<VulkanSwapchain>(*this, window_native_handle, width, height, image_count);
}

ImGuiRendererPtr VulkanDevice::CreateImGuiRenderer(void* glfw_window, Swapchain& swapchain)
{
    return std::make_unique<VulkanImGuiRenderer>(*this, glfw_window, swapchain);
}

}  // namespace gpu
