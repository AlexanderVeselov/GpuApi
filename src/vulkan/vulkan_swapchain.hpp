#pragma once

#include "gpu_swapchain.hpp"

#include <vulkan/vulkan.h>

namespace gpu
{
class VulkanDevice;

class VulkanSwapchain final : public Swapchain
{
public:
    VulkanSwapchain(VulkanDevice& device, void* window_native_handle, uint32_t width, uint32_t height,
        uint32_t image_count);
    ~VulkanSwapchain() override;

    void Present() override;

private:
    void CreateSurface(void* window_native_handle);
    void CreateSwapchain();
    void DestroySwapchain();
    void Recreate();
    /// Returns false when the swapchain does not fit the window anymore.
    bool AcquireNextImage();

private:
    VulkanDevice& device_;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkQueue present_queue_ = VK_NULL_HANDLE;
    VkFence image_acquired_fence_ = VK_NULL_HANDLE;
    /// One per image: signaled when the image is ready to be presented.
    std::vector<VkSemaphore> present_semaphores_;
    uint32_t requested_width_ = 0;
    uint32_t requested_height_ = 0;
    uint32_t requested_image_count_ = 0;
    uint32_t present_queue_family_index_ = UINT32_MAX;
};

}  // namespace gpu
