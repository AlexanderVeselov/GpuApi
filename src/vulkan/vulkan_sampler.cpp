#include "vulkan_sampler.hpp"

#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"

#include <algorithm>

namespace gpu
{
namespace
{
VkFilter ToVkFilter(SamplerFilter filter)
{
    switch (filter)
    {
    case SamplerFilter::kNearest:
        return VK_FILTER_NEAREST;
    case SamplerFilter::kLinear:
        return VK_FILTER_LINEAR;
    }

    return VK_FILTER_LINEAR;
}

VkSamplerAddressMode ToVkAddressMode(SamplerAddressMode mode)
{
    switch (mode)
    {
    case SamplerAddressMode::kRepeat:
        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case SamplerAddressMode::kClampToEdge:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }

    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

VkCompareOp ToVkCompareOp(SamplerComparisonFunc func)
{
    switch (func)
    {
    case SamplerComparisonFunc::kNever:
        return VK_COMPARE_OP_NEVER;
    case SamplerComparisonFunc::kLess:
        return VK_COMPARE_OP_LESS;
    case SamplerComparisonFunc::kEqual:
        return VK_COMPARE_OP_EQUAL;
    case SamplerComparisonFunc::kLessEqual:
        return VK_COMPARE_OP_LESS_OR_EQUAL;
    case SamplerComparisonFunc::kGreater:
        return VK_COMPARE_OP_GREATER;
    case SamplerComparisonFunc::kNotEqual:
        return VK_COMPARE_OP_NOT_EQUAL;
    case SamplerComparisonFunc::kGreaterEqual:
        return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case SamplerComparisonFunc::kAlways:
        return VK_COMPARE_OP_ALWAYS;
    case SamplerComparisonFunc::kNone:
        return VK_COMPARE_OP_ALWAYS;
    }

    return VK_COMPARE_OP_ALWAYS;
}
}  // namespace

VulkanSampler::VulkanSampler(VulkanDevice& device, SamplerDesc const& desc) : Sampler(desc), device_(device)
{
    VkSamplerCreateInfo create_info = {};
    create_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    // As the Direct3D filters: anisotropic filtering is linear, and the mips are filtered like magnified texels.
    bool const anisotropic = desc.max_anisotropy > 1;
    create_info.magFilter = anisotropic ? VK_FILTER_LINEAR : ToVkFilter(desc.mag_filter);
    create_info.minFilter = anisotropic ? VK_FILTER_LINEAR : ToVkFilter(desc.min_filter);
    create_info.mipmapMode = create_info.magFilter == VK_FILTER_NEAREST ? VK_SAMPLER_MIPMAP_MODE_NEAREST
                                                                        : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    create_info.addressModeU = ToVkAddressMode(desc.address_u);
    create_info.addressModeV = ToVkAddressMode(desc.address_v);
    create_info.addressModeW = ToVkAddressMode(desc.address_w);
    create_info.mipLodBias = desc.mip_lod_bias;
    float const requested_anisotropy = static_cast<float>((std::max)(1u, (std::min)(desc.max_anisotropy, 16u)));
    create_info.anisotropyEnable = device_.SupportsSamplerAnisotropy() && requested_anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    create_info.maxAnisotropy = create_info.anisotropyEnable
        ? (std::min)(requested_anisotropy, device_.GetMaxSamplerAnisotropy())
        : 1.0f;
    create_info.compareEnable = desc.comparison_func != SamplerComparisonFunc::kNone ? VK_TRUE : VK_FALSE;
    create_info.compareOp = ToVkCompareOp(desc.comparison_func);
    create_info.minLod = 0.0f;
    create_info.maxLod = VK_LOD_CLAMP_NONE;
    create_info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    create_info.unnormalizedCoordinates = VK_FALSE;

    VkResult status = vkCreateSampler(device_.GetDevice(), &create_info, nullptr, &sampler_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan sampler");
}

VulkanSampler::~VulkanSampler()
{
    if (sampler_ != VK_NULL_HANDLE)
    {
        vkDestroySampler(device_.GetDevice(), sampler_, nullptr);
    }
}

}  // namespace gpu
