#pragma once

#include "gpu_queue.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <deque>

namespace gpu
{
class VulkanDevice;
class VulkanCommandBuffer;

class VulkanQueue final : public Queue
{
public:
    VulkanQueue(VulkanDevice& device, uint32_t queue_family_index);
    ~VulkanQueue() override;

    CommandBufferPtr CreateCommandBuffer() override;
    void Submit(CommandBufferPtr cmd_buffer) override;
    void WaitIdle() override;

    /// Signals a binary semaphore after everything submitted so far.
    void SignalSemaphore(VkSemaphore semaphore);

    VkQueue GetQueue() const { return queue_; }
    VkCommandPool GetCommandPool() const { return command_pool_; }

private:
    struct InFlightSubmission
    {
        uint64_t value = 0;
        CommandBufferPtr command_buffer;
    };

    void CollectCompletedSubmissions();

private:
    VulkanDevice& device_;
    uint32_t queue_family_index_ = 0;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    /// Timeline semaphore that counts the finished submissions.
    VkSemaphore timeline_ = VK_NULL_HANDLE;
    uint64_t next_value_ = 1;
    std::deque<InFlightSubmission> in_flight_submissions_;
};

}  // namespace gpu
