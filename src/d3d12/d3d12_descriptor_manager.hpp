#pragma once

#include "d3d12_common.hpp"
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace gpu
{
class D3D12Device;

enum class D3D12DescriptorHeapId
{
    CPU_CBV_SRV_UAV,
    CPU_RTV,
    CPU_DSV,
    CPU_SAMPLER,

    GPU_CBV_SRV_UAV,
    GPU_SAMPLER
};

struct D3D12Descriptor
{
    D3D12DescriptorHeapId heap = D3D12DescriptorHeapId::CPU_CBV_SRV_UAV;
    uint32_t index = UINT32_MAX;

    bool IsValid() const { return index != UINT32_MAX; }
};

class D3D12DescriptorHeapAllocator
{
public:
    D3D12DescriptorHeapAllocator(D3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity,
        bool shader_visible);

    uint32_t Allocate();
    /// Returns nothing when the heap has no contiguous range of this size.
    std::vector<uint32_t> AllocateRange(uint32_t count);
    void Free(uint32_t index);

    D3D12_CPU_DESCRIPTOR_HANDLE CPU(uint32_t index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE GPU(uint32_t index) const;

    bool IsShaderVisible() const { return shader_visible_; }
    ID3D12DescriptorHeap* Heap() const { return heap_.Get(); }

private:
    ComPtr<ID3D12DescriptorHeap> heap_;

    D3D12_CPU_DESCRIPTOR_HANDLE cpu_start_{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_start_{};

    uint32_t descriptor_size_ = 0;
    uint32_t capacity_ = 0;
    bool shader_visible_ = false;

    std::vector<uint32_t> free_list_;
    std::vector<bool> allocated_;
};

class D3D12DescriptorManager
{
public:
    explicit D3D12DescriptorManager(D3D12Device& device);

    D3D12Descriptor AllocateCPUCBVSRVUAV();
    D3D12Descriptor AllocateCPURTV();
    D3D12Descriptor AllocateCPUDSV();
    D3D12Descriptor AllocateCPUSampler();

    D3D12Descriptor AllocateGPUCBVSRVUAV();
    D3D12Descriptor AllocateGPUSampler();
    std::vector<D3D12Descriptor> AllocateGPUCBVSRVUAV(uint32_t count);
    std::vector<D3D12Descriptor> AllocateGPUSampler(uint32_t count);

    void Free(D3D12Descriptor descriptor);

    D3D12_CPU_DESCRIPTOR_HANDLE GetCPU(D3D12Descriptor descriptor) const;
    D3D12_GPU_DESCRIPTOR_HANDLE GetGPU(D3D12Descriptor descriptor) const;

    D3D12Descriptor CopyToGPUCBVSRVUAV(D3D12Descriptor src);
    D3D12Descriptor CopyToGPUSampler(D3D12Descriptor src);
    std::vector<D3D12Descriptor> CopyToGPUCBVSRVUAV(std::vector<D3D12Descriptor> const& src);
    std::vector<D3D12Descriptor> CopyToGPUSampler(std::vector<D3D12Descriptor> const& src);
    void CopyToExistingGPUCBVSRVUAV(std::vector<D3D12Descriptor> const& dst, std::vector<D3D12Descriptor> const& src);
    void CopyToExistingGPUSampler(std::vector<D3D12Descriptor> const& dst, std::vector<D3D12Descriptor> const& src);

    /// A number that no descriptor set has used for its bindings before.
    uint64_t NextBindingsVersion() { return ++last_bindings_version_; }

    ID3D12DescriptorHeap* GetGPUCBVSRVUAVHeap() const;
    ID3D12DescriptorHeap* GetGPUSamplerHeap() const;

private:
    std::vector<D3D12Descriptor> AllocateGPURange(D3D12DescriptorHeapId heap, uint32_t count);
    D3D12DescriptorHeapAllocator& GetAllocator(D3D12DescriptorHeapId heap);
    D3D12DescriptorHeapAllocator const& GetAllocator(D3D12DescriptorHeapId heap) const;

private:
    D3D12Device& device_;

    D3D12DescriptorHeapAllocator cpu_cbv_srv_uav_;
    D3D12DescriptorHeapAllocator cpu_rtv_;
    D3D12DescriptorHeapAllocator cpu_dsv_;
    D3D12DescriptorHeapAllocator cpu_sampler_;

    D3D12DescriptorHeapAllocator gpu_cbv_srv_uav_;
    D3D12DescriptorHeapAllocator gpu_sampler_;

    uint64_t last_bindings_version_ = 0;
};

/// Contiguous descriptors in a shader-visible heap. A descriptor set and the command buffers that use
/// its descriptors own them together: they are free again after the GPU has read them.
class D3D12DescriptorRange
{
public:
    D3D12DescriptorRange(D3D12DescriptorManager& manager, std::vector<D3D12Descriptor> descriptors)
        : manager_(manager), descriptors_(std::move(descriptors))
    {
    }

    ~D3D12DescriptorRange()
    {
        for (D3D12Descriptor descriptor : descriptors_)
        {
            manager_.Free(descriptor);
        }
    }

    D3D12DescriptorRange(D3D12DescriptorRange const&) = delete;
    D3D12DescriptorRange& operator=(D3D12DescriptorRange const&) = delete;

    std::vector<D3D12Descriptor> const& GetDescriptors() const { return descriptors_; }
    D3D12_GPU_DESCRIPTOR_HANDLE GetGPU() const { return manager_.GetGPU(descriptors_.front()); }

private:
    D3D12DescriptorManager& manager_;
    std::vector<D3D12Descriptor> descriptors_;
};

using D3D12DescriptorRangePtr = std::shared_ptr<D3D12DescriptorRange>;
}  // namespace gpu
