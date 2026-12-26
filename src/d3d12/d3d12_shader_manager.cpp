#include "d3d12_shader_manager.hpp"

#include "d3d12_common.hpp"
#include "d3d12_exception.hpp"
#include "d3d12_shader_reflection.hpp"

#include <d3d12shader.h>

namespace gpu
{
namespace
{
ShaderReflection BuildReflection(IDxcUtils& utils, IDxcBlob&, IDxcBlob* dxc_reflection, char const* root_constants_name)
{
    DxcBuffer buffer = {};
    buffer.Size = dxc_reflection->GetBufferSize();
    buffer.Ptr = dxc_reflection->GetBufferPointer();

    ComPtr<ID3D12ShaderReflection> reflection;
    ThrowIfFailed(utils.CreateReflection(&buffer, IID_PPV_ARGS(&reflection)));
    return BuildD3D12ShaderReflection(reflection.Get(), root_constants_name);
}

ShaderTarget GetTarget()
{
    ShaderTarget target;
    target.name = "dxil";
    target.arguments = {L"-Zpr", L"-D", L"IMAGE_FORMAT(format)=", L"-D", L"ROOT_CONSTANTS=", L"-D", L"D3D12=1"};
    target.debug_arguments = {DXC_ARG_DEBUG_NAME_FOR_SOURCE};
    target.separate_reflection = true;
    target.build_reflection = BuildReflection;
    return target;
}
}  // namespace

D3D12ShaderManager::D3D12ShaderManager() : ShaderManager(GetTarget()) {}

}  // namespace gpu
