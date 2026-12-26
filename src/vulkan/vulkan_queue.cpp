#include "vulkan_queue.hpp"

#include "vulkan_command_buffer.hpp"
#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"

#include <utility>

namespace gpu
{
VulkanQueue::VulkanQueue(VulkanDevice& device, uint32_t queue_family_index)
    : device_(device), queue_family_index_(queue_family_index)
{
    vkGetDeviceQueue(device_.GetDevice(), queue_family_index_, 0, &queue_);

    VkCommandPoolCreateInfo command_pool_info{};
    command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    command_pool_info.queueFamilyIndex = queue_family_index_;

    VkResult status = vkCreateCommandPool(device_.GetDevice(), &command_pool_info, nullptr, &command_pool_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan command pool");

    VkSemaphoreTypeCreateInfo type_info{};
    type_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    type_info.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphore_info{};
    semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    semaphore_info.pNext = &type_info;
    status = vkCreateSemaphore(device_.GetDevice(), &semaphore_info, nullptr, &timeline_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan timeline semaphore");
}

VulkanQueue::~VulkanQueue()
{
    WaitIdle();

    vkDestroySemaphore(device_.GetDevice(), timeline_, nullptr);
    vkDestroyCommandPool(device_.GetDevice(), command_pool_, nullptr);
}

CommandBufferPtr VulkanQueue::CreateCommandBuffer()
{
    return std::make_unique<VulkanCommandBuffer>(device_, command_pool_);
}

void VulkanQueue::Submit(CommandBufferPtr cmd_buffer)
{
    auto* vulkan_command_buffer = dynamic_cast<VulkanCommandBuffer*>(cmd_buffer.get());
    THROW_IF(!vulkan_command_buffer, "Command buffer does not belong to the Vulkan backend");
    CollectCompletedSubmissions();

    vulkan_command_buffer->Close();

    VkCommandBuffer vk_command_buffer = vulkan_command_buffer->GetCommandBuffer();
    uint64_t const value = next_value_;

    VkTimelineSemaphoreSubmitInfo timeline_info{};
    timeline_info.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
    timeline_info.signalSemaphoreValueCount = 1;
    timeline_info.pSignalSemaphoreValues = &value;

    VkSubmitInfo submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.pNext = &timeline_info;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &vk_command_buffer;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &timeline_;

    VkResult status = vkQueueSubmit(queue_, 1, &submit_info, VK_NULL_HANDLE);
    VK_THROW_IF_FAILED(status, "Failed to submit Vulkan command buffer");

    ++next_value_;
    in_flight_submissions_.push_back({value, std::move(cmd_buffer)});
}

void VulkanQueue::SignalSemaphore(VkSemaphore semaphore)
{
    VkSubmitInfo submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &semaphore;

    VkResult status = vkQueueSubmit(queue_, 1, &submit_info, VK_NULL_HANDLE);
    VK_THROW_IF_FAILED(status, "Failed to signal Vulkan semaphore");
}

void VulkanQueue::WaitIdle()
{
    uint64_t const last_submitted_value = next_value_ - 1;
    if (last_submitted_value != 0)
    {
        VkSemaphoreWaitInfo wait_info{};
        wait_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        wait_info.semaphoreCount = 1;
        wait_info.pSemaphores = &timeline_;
        wait_info.pValues = &last_submitted_value;
        VkResult status = vkWaitSemaphores(device_.GetDevice(), &wait_info, UINT64_MAX);
        VK_THROW_IF_FAILED(status, "Failed to wait for Vulkan queue idle");
    }

    // Destroy the command buffers after the queue no longer tracks them: the resources they release
    // call back into WaitIdle().
    std::deque<InFlightSubmission> submissions_to_release;
    submissions_to_release.swap(in_flight_submissions_);
}

void VulkanQueue::CollectCompletedSubmissions()
{
    uint64_t completed_value = 0;
    VkResult status = vkGetSemaphoreCounterValue(device_.GetDevice(), timeline_, &completed_value);
    VK_THROW_IF_FAILED(status, "Failed to query Vulkan timeline semaphore");

    // See WaitIdle().
    std::deque<InFlightSubmission> submissions_to_release;
    while (!in_flight_submissions_.empty() && in_flight_submissions_.front().value <= completed_value)
    {
        submissions_to_release.push_back(std::move(in_flight_submissions_.front()));
        in_flight_submissions_.pop_front();
    }
}

}  // namespace gpu
