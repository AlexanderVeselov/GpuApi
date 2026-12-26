#include "vulkan_shader_manager.hpp"

#include "vulkan_shader_reflection.hpp"

#include <cstring>
#include <stdexcept>

namespace gpu
{
namespace
{
ShaderReflection BuildReflection(IDxcUtils&, IDxcBlob& code, IDxcBlob*, char const* root_constants_name)
{
    if (code.GetBufferSize() % sizeof(uint32_t) != 0)
    {
        throw std::runtime_error("VulkanShaderManager: the size of the SPIR-V code is not a multiple of four");
    }

    std::vector<uint32_t> spirv(code.GetBufferSize() / sizeof(uint32_t));
    std::memcpy(spirv.data(), code.GetBufferPointer(), code.GetBufferSize());
    return BuildVulkanShaderReflection(spirv, root_constants_name);
}

ShaderTarget GetTarget()
{
    ShaderTarget target;
    target.name = "spv";
    target.arguments = {L"-spirv", L"-fspv-target-env=vulkan1.2", L"-fspv-extension=SPV_EXT_descriptor_indexing",
        L"-fspv-extension=SPV_KHR_ray_query", L"-fspv-extension=SPV_KHR_ray_tracing",
        L"-fspv-extension=SPV_KHR_shader_draw_parameters",
        // Buffer packing, SV_InstanceID and SV_Position.w as in Direct3D.
        L"-fvk-use-dx-layout", L"-fvk-support-nonzero-base-instance", L"-fvk-use-dx-position-w", L"-Zpr",
        L"-D", L"IMAGE_FORMAT(format)=[[vk::image_format(format)]]",
        L"-D", L"ROOT_CONSTANTS=[[vk::push_constant]]", L"-D", L"VULKAN=1"};
    target.build_reflection = BuildReflection;
    return target;
}
}  // namespace

VulkanShaderManager::VulkanShaderManager() : ShaderManager(GetTarget()) {}

}  // namespace gpu
