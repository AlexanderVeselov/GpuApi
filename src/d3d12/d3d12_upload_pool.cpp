#include "d3d12_upload_pool.hpp"
#include "d3d12_exception.hpp"

#include <stdexcept>
#include <utility>

namespace gpu
{
D3D12UploadPool::Allocation D3D12UploadPool::Allocate(uint64_t size, uint64_t alignment)
{
    if (size > kPageSize)
    {
        throw std::runtime_error("D3D12UploadPool::Allocate: allocation does not fit into a page");
    }

    if (current_page_ && current_page_.use_count() == 1)
    {
        // No command buffer copies from the page anymore.
        current_page_->used = 0;
    }

    uint64_t offset = current_page_ ? (current_page_->used + alignment - 1) & ~(alignment - 1) : 0;
    if (!current_page_ || offset + size > kPageSize)
    {
        current_page_ = AcquirePage();
        offset = 0;
    }

    current_page_->used = offset + size;
    return {current_page_, offset, current_page_->data + offset};
}

D3D12UploadPool::PagePtr D3D12UploadPool::AcquirePage()
{
    std::unique_ptr<Page> page;
    if (!free_pages_.empty())
    {
        page = std::move(free_pages_.back());
        free_pages_.pop_back();
        page->used = 0;
    }
    else
    {
        D3D12_HEAP_PROPERTIES heap_properties = {};
        heap_properties.Type = D3D12_HEAP_TYPE_UPLOAD;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = kPageSize;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc = {1, 0};
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        page = std::make_unique<Page>();
        ThrowIfFailed(device_.CreateCommittedResource(&heap_properties, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&page->resource)));

        // The page stays mapped; releasing the resource unmaps it.
        D3D12_RANGE const read_range = {};
        void* data = nullptr;
        ThrowIfFailed(page->resource->Map(0, &read_range, &data));
        page->data = static_cast<uint8_t*>(data);
    }

    return PagePtr(page.release(), [this](Page* released) { ReleasePage(std::unique_ptr<Page>(released)); });
}

void D3D12UploadPool::ReleasePage(std::unique_ptr<Page> page)
{
    if (free_pages_.size() < kMaxFreePages)
    {
        free_pages_.push_back(std::move(page));
    }
}

}  // namespace gpu
