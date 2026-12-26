#pragma once

#include "../common/shader_manager.hpp"

namespace gpu
{
/// Compiles HLSL to SPIR-V.
class VulkanShaderManager final : public ShaderManager
{
public:
    VulkanShaderManager();
};

}  // namespace gpu
