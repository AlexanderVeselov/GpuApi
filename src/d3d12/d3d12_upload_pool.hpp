#pragma once

#include "../common/upload_pool.hpp"
#include "d3d12_common.hpp"

namespace gpu
{
using D3D12UploadPool = UploadPool<ComPtr<ID3D12Resource>>;

std::unique_ptr<D3D12UploadPool> CreateD3D12UploadPool(ID3D12Device& device);

}  // namespace gpu
