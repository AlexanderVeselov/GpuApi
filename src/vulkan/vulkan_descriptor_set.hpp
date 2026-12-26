#pragma once

#include "gpu_descriptor_set.hpp"
#include "vulkan_pipeline_layout.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace gpu
{
class VulkanBuffer;
class VulkanDescriptorResource;
class VulkanDevice;

/// Native descriptor sets. They must not change while a command buffer that uses them is recorded or
/// runs, so a VulkanDescriptorSet has several of them, and the command buffers keep the ones they bound.
class VulkanDescriptorSetInstance
{
public:
    VulkanDescriptorSetInstance(VulkanDevice& device, VulkanPipelineLayout const& layout);
    ~VulkanDescriptorSetInstance();
    VulkanDescriptorSetInstance(VulkanDescriptorSetInstance const&) = delete;
    VulkanDescriptorSetInstance& operator=(VulkanDescriptorSetInstance const&) = delete;

    std::vector<VkDescriptorSet> const& GetDescriptorSets() const { return descriptor_sets_; }

private:
    friend class VulkanDescriptorSet;

    VulkanDevice& device_;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> descriptor_sets_;
    /// The version of each slot that was written last.
    std::vector<uint64_t> versions_;
};

using VulkanDescriptorSetInstancePtr = std::shared_ptr<VulkanDescriptorSetInstance>;

class VulkanDescriptorSet final : public DescriptorSet
{
public:
    explicit VulkanDescriptorSet(VulkanDevice& device, VulkanPipelineLayout const& layout);
    ~VulkanDescriptorSet() override;

    VulkanDescriptorSet(VulkanDescriptorSet const&) = delete;
    VulkanDescriptorSet& operator=(VulkanDescriptorSet const&) = delete;
    VulkanDescriptorSet(VulkanDescriptorSet&&) = delete;
    VulkanDescriptorSet& operator=(VulkanDescriptorSet&&) = delete;

    void BindBuffer(Buffer& buffer, uint32_t binding, uint32_t space) override;
    void BindImage(Image& image, uint32_t binding, uint32_t space) override;
    void BindImage(Image& image, ImageView const& view, uint32_t binding, uint32_t space) override;
    void BindImageArray(std::vector<ImageDescriptor> const& images, uint32_t binding, uint32_t space) override;
    void BindAccelerationStructure(AccelerationStructure& acceleration_structure, uint32_t binding,
        uint32_t space) override;
    void BindSampler(Sampler& sampler, uint32_t binding, uint32_t space) override;
    void Clear() override;

    void OnResourceDestroyed(VulkanDescriptorResource& resource);
    void OnResourceChanged(VulkanDescriptorResource& resource);

    VulkanPipelineLayout const& GetLayout() const { return layout_; }

    /// Native sets with the current bindings.
    VulkanDescriptorSetInstancePtr GetInstance();

private:
    struct Element
    {
        /// Null for samplers, which the device keeps.
        VulkanDescriptorResource* resource = nullptr;
        VulkanBuffer* buffer = nullptr;
        VkDescriptorImageInfo image = {};
        VkAccelerationStructureKHR acceleration_structure = VK_NULL_HANDLE;
        bool bound = false;
    };

    /// A binding of the pipeline layout and what is bound there.
    struct Slot
    {
        VulkanBinding binding;
        std::vector<Element> elements;
        uint64_t version = 0;
    };

    /// nullptr when the binding is missing and skip_missing_bindings_ is set.
    Slot* FindSlot(uint32_t binding, uint32_t space, ShaderResourceType resource_type, char const* caller);
    void Bind(Slot& slot, std::vector<Element> elements);
    Element MakeImageElement(Image& image, ImageView const& view, VulkanBinding const& binding) const;
    void Write(VulkanDescriptorSetInstance& instance, Slot const& slot) const;

private:
    VulkanDevice& device_;
    VulkanPipelineLayout const& layout_;
    std::vector<Slot> slots_;
    std::unordered_map<VulkanDescriptorResource*, uint32_t> resource_uses_;
    std::vector<VulkanDescriptorSetInstancePtr> instances_;
    size_t current_instance_ = 0;
};

}  // namespace gpu
