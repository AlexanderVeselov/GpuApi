#pragma once

#include "gpu_device.hpp"

#include "vulkan_memory_manager.hpp"
#include "vulkan_upload_pool.hpp"

#include <vulkan/vulkan.h>

#include <memory>
#include <vector>

namespace gpu
{
class VulkanApi;

class VulkanDevice final : public Device
{
public:
    VulkanDevice(VulkanApi& api, VkPhysicalDevice physical_device);
    ~VulkanDevice() override;

    BufferPtr CreateBuffer(std::size_t size, std::uint32_t stride, BufferFlags flags) override;
    AccelerationStructurePtr
    CreateBottomLevelAccelerationStructure(std::vector<AccelerationStructureGeometryDesc> const& geometries) override;
    AccelerationStructurePtr CreateTopLevelAccelerationStructure(uint32_t instance_count) override;
    ImagePtr CreateImage(uint32_t width, uint32_t height, ImageFormat format, ImageFlags flags, uint32_t mip_count = 1,
        uint32_t array_size = 1) override;

    Queue& GetQueue(QueueType queue_type) override;

    GraphicsPipelinePtr CreateGraphicsPipeline(GraphicsPipelineDesc const& pipeline_desc) override;
    ComputePipelinePtr CreateComputePipeline(char const* cs_filename,
        char const* root_constants_name = "g_RootConstants") override;
    void WaitIdle() override;

    SwapchainPtr CreateSwapchain(void* window_native_handle, std::uint32_t width, std::uint32_t height,
        std::uint32_t image_count) override;
    ImGuiRendererPtr CreateImGuiRenderer(void* glfw_window, Swapchain& swapchain) override;
    bool SupportsRayQuery() const override { return ray_query_supported_; }

    VulkanApi& GetApi() const { return api_; }
    VkPhysicalDevice GetPhysicalDevice() const { return physical_device_; }
    VkDevice GetDevice() const { return device_; }
    VulkanMemoryManager& GetMemoryManager() const { return *memory_manager_; }
    VulkanUploadPool& GetUploadPool() const { return *upload_pool_; }
    bool SupportsPartiallyBoundDescriptors() const { return partially_bound_supported_; }
    bool SupportsSamplerAnisotropy() const { return sampler_anisotropy_supported_; }
    float GetMaxSamplerAnisotropy() const { return max_sampler_anisotropy_; }

    uint32_t GetGraphicsQueueFamilyIndex() const { return graphics_queue_family_index_; }
    uint32_t GetComputeQueueFamilyIndex() const { return compute_queue_family_index_; }
    uint32_t GetTransferQueueFamilyIndex() const { return transfer_queue_family_index_; }

private:
    void FindQueueFamilyIndices();
    bool HasExtensions(std::vector<char const*> const& names) const;
    void CreateLogicalDevice();
    AccelerationStructurePtr CreateAccelerationStructure(AccelerationStructureType type, uint64_t size,
        uint64_t build_scratch_size);
    SamplerPtr CreateSampler(SamplerDesc const& desc) override;

private:
    VulkanApi& api_;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    std::unique_ptr<VulkanMemoryManager> memory_manager_;
    std::unique_ptr<VulkanUploadPool> upload_pool_;

    uint32_t graphics_queue_family_index_ = UINT32_MAX;
    uint32_t compute_queue_family_index_ = UINT32_MAX;
    uint32_t transfer_queue_family_index_ = UINT32_MAX;

    std::unique_ptr<Queue> graphics_queue_;
    std::unique_ptr<Queue> compute_queue_;
    std::unique_ptr<Queue> transfer_queue_;
    bool ray_query_supported_ = false;
    bool partially_bound_supported_ = false;
    bool sampler_anisotropy_supported_ = false;
    float max_sampler_anisotropy_ = 1.0f;
};

}  // namespace gpu
