#pragma once

#include "d3d12_common.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace gpu
{
/// Upload memory for D3D12CommandBuffer::UploadImage. Creating and destroying an upload buffer costs
/// far more than filling it with a texture mip, so the uploads share mapped pages. A command buffer
/// keeps the pages it copies from; the last one to go returns a page to the pool.
class D3D12UploadPool
{
public:
    static constexpr uint64_t kPageSize = 8ull << 20;

    struct Page
    {
        ComPtr<ID3D12Resource> resource;
        uint8_t* data = nullptr;
        uint64_t used = 0;
    };
    using PagePtr = std::shared_ptr<Page>;

    struct Allocation
    {
        PagePtr page;
        uint64_t offset = 0;
        uint8_t* data = nullptr;
    };

    explicit D3D12UploadPool(ID3D12Device& device) : device_(device) {}
    D3D12UploadPool(D3D12UploadPool const&) = delete;
    D3D12UploadPool& operator=(D3D12UploadPool const&) = delete;

    /// size is at most kPageSize, alignment a power of two.
    Allocation Allocate(uint64_t size, uint64_t alignment);

private:
    PagePtr AcquirePage();
    void ReleasePage(std::unique_ptr<Page> page);

private:
    /// A mapped page takes address space, which a 32-bit process is short of: keep only a few unused ones.
    static constexpr size_t kMaxFreePages = 2;

    ID3D12Device& device_;
    std::vector<std::unique_ptr<Page>> free_pages_;
    /// The page being filled. Declared last: releasing it needs free_pages_.
    PagePtr current_page_;
};

}  // namespace gpu
