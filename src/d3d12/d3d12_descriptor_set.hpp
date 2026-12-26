#pragma once

#include "d3d12_common.hpp"
#include "d3d12_descriptor_manager.hpp"
#include "d3d12_pipeline_layout.hpp"
#include "gpu_descriptor_set.hpp"
#include "gpu_image.hpp"

#include <cstdint>
#include <vector>

namespace gpu
{
class D3D12AccelerationStructure;
class D3D12Buffer;
class D3D12Device;
class D3D12Image;
class D3D12Sampler;

class D3D12DescriptorSet : public DescriptorSet
{
public:
    struct BoundDescriptor
    {
        uint32_t binding = 0;
        uint32_t space = 0;
        uint32_t root_parameter_index = 0;

        std::vector<D3D12Descriptor> cpu_descriptors;
        D3D12DescriptorRangePtr gpu_range;
        std::vector<D3D12Buffer*> buffers;
    };

    D3D12DescriptorSet(D3D12Device& device, D3D12PipelineLayout const& layout);
    ~D3D12DescriptorSet();

    D3D12DescriptorSet(D3D12DescriptorSet const&) = delete;
    D3D12DescriptorSet& operator=(D3D12DescriptorSet const&) = delete;

    D3D12DescriptorSet(D3D12DescriptorSet&& other) noexcept = delete;
    D3D12DescriptorSet& operator=(D3D12DescriptorSet&& other) noexcept = delete;

    void BindBuffer(Buffer& buffer, uint32_t binding, uint32_t space) override;
    void BindImage(Image& image, uint32_t binding, uint32_t space) override;
    void BindImage(Image& image, ImageView const& view, uint32_t binding, uint32_t space) override;
    void BindImageArray(std::vector<ImageDescriptor> const& images, uint32_t binding, uint32_t space) override;
    void BindAccelerationStructure(AccelerationStructure& acceleration_structure, uint32_t binding,
        uint32_t space) override;
    void BindSampler(Sampler& sampler, uint32_t binding, uint32_t space) override;

    void BindBuffer(D3D12Buffer& buffer, uint32_t binding, uint32_t space);
    void BindImage(D3D12Image& image, uint32_t binding, uint32_t space);
    void BindImage(D3D12Image& image, ImageView const& view, uint32_t binding, uint32_t space);
    void BindAccelerationStructure(D3D12AccelerationStructure& acceleration_structure, uint32_t binding,
        uint32_t space);
    void BindSampler(D3D12Sampler& sampler, uint32_t binding, uint32_t space);
    void OnBufferResized(D3D12Buffer& buffer);
    void OnBufferDestroyed(D3D12Buffer& buffer);

    D3D12PipelineLayout const& GetLayout() const { return layout_; }
    std::vector<BoundDescriptor> const& GetBoundDescriptors() const { return descriptors_; }
    /// Changes with every binding. No two sets have the same version.
    uint64_t GetVersion() const { return version_; }

    void Clear() override;

private:
    void UnregisterBuffers(BoundDescriptor& descriptor);
    // nullptr when the binding is missing and skip_missing_bindings_ is set.
    D3D12Binding const* FindBinding(uint32_t binding, uint32_t space) const;
    BoundDescriptor& FindOrCreateBoundDescriptor(D3D12Binding const& binding);
    void BindDescriptor(D3D12Binding const& binding, D3D12Descriptor cpu_descriptor);
    void BindDescriptors(D3D12Binding const& binding, std::vector<D3D12Descriptor> cpu_descriptors);
    void RefreshDescriptors(BoundDescriptor const& descriptor);

private:
    D3D12DescriptorManager& descriptor_manager_;
    D3D12PipelineLayout const& layout_;
    std::vector<BoundDescriptor> descriptors_;
    uint64_t version_ = 0;
};

}  // namespace gpu
