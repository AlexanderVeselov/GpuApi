#include "d3d12_upload_pool.hpp"
#include "d3d12_exception.hpp"

namespace gpu
{
std::unique_ptr<D3D12UploadPool> CreateD3D12UploadPool(ID3D12Device& device)
{
    auto create_page = [&device]
    {
        D3D12_HEAP_PROPERTIES heap_properties = {};
        heap_properties.Type = D3D12_HEAP_TYPE_UPLOAD;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = D3D12UploadPool::kPageSize;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc = {1, 0};
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        auto page = std::make_unique<D3D12UploadPool::Page>();
        ThrowIfFailed(device.CreateCommittedResource(&heap_properties, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&page->resource)));

        // Releasing the resource unmaps it.
        D3D12_RANGE const read_range = {};
        void* data = nullptr;
        ThrowIfFailed(page->resource->Map(0, &read_range, &data));
        page->data = static_cast<uint8_t*>(data);
        return page;
    };
    return std::make_unique<D3D12UploadPool>(create_page);
}

}  // namespace gpu
