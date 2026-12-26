#pragma once

#include "../common/shader_manager.hpp"

namespace gpu
{
/// Compiles HLSL to DXIL.
class D3D12ShaderManager final : public ShaderManager
{
public:
    D3D12ShaderManager();
};

}  // namespace gpu
