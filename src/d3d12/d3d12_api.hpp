#pragma once

#include "d3d12_common.hpp"
#include "d3d12_shader_manager.hpp"
#include "gpu_api.hpp"

#include <vector>

namespace gpu
{
using Microsoft::WRL::ComPtr;

class D3D12Api : public Api
{
public:
    D3D12Api();
    DevicePtr CreateDevice() override;
    DevicePtr CreateDevice(uint32_t adapter_index);
    void SetShaderPath(char const* shader_path) override;
    void SetShaderCachePath(char const* cache_path) override;
    void PrecompileShaders() override;

    IDXGIFactory4* GetDXGIFactory() const { return dxgi_factory_.Get(); }
    D3D12ShaderManager& GetShaderManager() { return shader_manager_; }

private:
    ComPtr<IDXGIFactory4> dxgi_factory_;
    std::vector<ComPtr<IDXGIAdapter1>> dxgi_adapters_;
    D3D12ShaderManager shader_manager_;
};

}  // namespace gpu
