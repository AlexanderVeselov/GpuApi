#pragma once

#include <algorithm>
#include <vector>

namespace gpu
{
class VulkanDescriptorSet;

/// A resource that descriptor sets refer to. Tells them when it is destroyed.
class VulkanDescriptorResource
{
public:
    void RegisterDescriptorSet(VulkanDescriptorSet& descriptor_set) { descriptor_sets_.push_back(&descriptor_set); }

    void UnregisterDescriptorSet(VulkanDescriptorSet& descriptor_set)
    {
        descriptor_sets_.erase(std::remove(descriptor_sets_.begin(), descriptor_sets_.end(), &descriptor_set),
            descriptor_sets_.end());
    }

protected:
    VulkanDescriptorResource() = default;
    ~VulkanDescriptorResource() = default;

    /// Removes the resource from its descriptor sets.
    void ReleaseDescriptors();
    /// Writes the resource's descriptors again after its native handle changed.
    void RefreshDescriptors();

private:
    std::vector<VulkanDescriptorSet*> descriptor_sets_;
};

}  // namespace gpu
