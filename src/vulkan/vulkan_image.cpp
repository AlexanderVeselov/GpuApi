#include "vulkan_image.hpp"

#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"

#include <stdexcept>

namespace gpu
{
VkFormat ToVkFormat(ImageFormat format)
{
    switch (format)
    {
    case ImageFormat::kRGBA32_Float:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ImageFormat::kRGBA32_UInt:
        return VK_FORMAT_R32G32B32A32_UINT;
    case ImageFormat::kRGBA32_SInt:
        return VK_FORMAT_R32G32B32A32_SINT;
    case ImageFormat::kRGBA16_Float:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case ImageFormat::kRGBA8_SInt:
        return VK_FORMAT_R8G8B8A8_SINT;
    case ImageFormat::kRGBA8_UInt:
        return VK_FORMAT_R8G8B8A8_UINT;
    case ImageFormat::kRGBA8_UNorm:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case ImageFormat::kRGBA8_SRGB:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case ImageFormat::kBGRA8_UNorm:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case ImageFormat::kBGRA8_SRGB:
        return VK_FORMAT_B8G8R8A8_SRGB;
    case ImageFormat::kRGB32_Float:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case ImageFormat::kRGB32_UInt:
        return VK_FORMAT_R32G32B32_UINT;
    case ImageFormat::kRGB32_SInt:
        return VK_FORMAT_R32G32B32_SINT;
    case ImageFormat::kRG32_Float:
        return VK_FORMAT_R32G32_SFLOAT;
    case ImageFormat::kRG32_UInt:
        return VK_FORMAT_R32G32_UINT;
    case ImageFormat::kRG32_SInt:
        return VK_FORMAT_R32G32_SINT;
    case ImageFormat::kRG16_Float:
        return VK_FORMAT_R16G16_SFLOAT;
    case ImageFormat::kR32_Float:
        return VK_FORMAT_R32_SFLOAT;
    case ImageFormat::kR32_UInt:
        return VK_FORMAT_R32_UINT;
    case ImageFormat::kR32_SInt:
        return VK_FORMAT_R32_SINT;
    case ImageFormat::kD32_Float:
        return VK_FORMAT_D32_SFLOAT;
    case ImageFormat::kR32_Typeless:
        // Depth that shaders read as floats.
        return VK_FORMAT_D32_SFLOAT;
    case ImageFormat::kR16_Float:
        return VK_FORMAT_R16_SFLOAT;
    case ImageFormat::kBC1_UNorm:
        return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case ImageFormat::kBC1_SRGB:
        return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
    case ImageFormat::kBC2_UNorm:
        return VK_FORMAT_BC2_UNORM_BLOCK;
    case ImageFormat::kBC2_SRGB:
        return VK_FORMAT_BC2_SRGB_BLOCK;
    case ImageFormat::kBC3_UNorm:
        return VK_FORMAT_BC3_UNORM_BLOCK;
    case ImageFormat::kBC3_SRGB:
        return VK_FORMAT_BC3_SRGB_BLOCK;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

ImageFormat FromVkFormat(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_R8G8B8A8_UNORM:
        return ImageFormat::kRGBA8_UNorm;
    case VK_FORMAT_B8G8R8A8_UNORM:
        return ImageFormat::kBGRA8_UNorm;
    case VK_FORMAT_R8G8B8A8_SRGB:
        return ImageFormat::kRGBA8_SRGB;
    case VK_FORMAT_B8G8R8A8_SRGB:
        return ImageFormat::kBGRA8_SRGB;
    default:
        return ImageFormat::kUnknown;
    }
}

bool IsDepthImage(Image const& image)
{
    return HasFlag(image.GetFlags(), ImageFlags::kDepthStencil) || image.GetFormat() == ImageFormat::kD32_Float
        || image.GetFormat() == ImageFormat::kR32_Typeless;
}

VkImageLayout ToVkImageLayout(ImageLayout layout, bool is_depth)
{
    switch (layout)
    {
    case ImageLayout::kUndefined:
        return VK_IMAGE_LAYOUT_UNDEFINED;
    case ImageLayout::kPresent:
        return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    case ImageLayout::kCopySrc:
        return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case ImageLayout::kCopyDst:
        return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    case ImageLayout::kRenderTarget:
        return is_depth ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case ImageLayout::kShaderRead:
        return is_depth ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case ImageLayout::kShaderReadWrite:
        return VK_IMAGE_LAYOUT_GENERAL;
    default:
        return VK_IMAGE_LAYOUT_UNDEFINED;
    }
}

FormatBlock GetFormatBlock(ImageFormat format)
{
    switch (format)
    {
    case ImageFormat::kRGBA32_Float:
    case ImageFormat::kRGBA32_UInt:
    case ImageFormat::kRGBA32_SInt:
        return {1, 16};
    case ImageFormat::kRGB32_Float:
    case ImageFormat::kRGB32_UInt:
    case ImageFormat::kRGB32_SInt:
        return {1, 12};
    case ImageFormat::kRGBA16_Float:
    case ImageFormat::kRG32_Float:
    case ImageFormat::kRG32_UInt:
    case ImageFormat::kRG32_SInt:
        return {1, 8};
    case ImageFormat::kR16_Float:
        return {1, 2};
    case ImageFormat::kBC1_UNorm:
    case ImageFormat::kBC1_SRGB:
        return {4, 8};
    case ImageFormat::kBC2_UNorm:
    case ImageFormat::kBC2_SRGB:
    case ImageFormat::kBC3_UNorm:
    case ImageFormat::kBC3_SRGB:
        return {4, 16};
    case ImageFormat::kUnknown:
        throw std::runtime_error("GetFormatBlock: unknown image format");
    default:
        return {1, 4};
    }
}

static VkImageUsageFlags ToVkImageUsage(ImageFlags flags)
{
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    if (HasFlag(flags, ImageFlags::kRenderTarget))
    {
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }

    if (HasFlag(flags, ImageFlags::kDepthStencil))
    {
        usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    }

    if (HasFlag(flags, ImageFlags::kShaderResource))
    {
        usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }

    if (HasFlag(flags, ImageFlags::kStorage))
    {
        usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }

    return usage;
}

VulkanImage::VulkanImage(VulkanDevice& device, uint32_t width, uint32_t height, ImageFormat format, uint32_t mip_count,
    uint32_t array_size, ImageFlags flags)
    : Image(width, height, format, mip_count, array_size, flags), device_(device), owns_image_(true)
{
    native_format_ = ToVkFormat(format);

    VkImageCreateInfo image_create_info{};
    image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_create_info.imageType = VK_IMAGE_TYPE_2D;
    if (HasFlag(flags, ImageFlags::kCubemap))
    {
        image_create_info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }
    if (HasFlag(flags, ImageFlags::kSrgbViews))
    {
        image_create_info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    }
    image_create_info.extent = {width, height, 1};
    image_create_info.mipLevels = mip_count;
    image_create_info.arrayLayers = array_size;
    image_create_info.format = native_format_;
    image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    image_create_info.usage = ToVkImageUsage(flags);
    image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkDevice logical_device = device_.GetDevice();
    VkResult status = vkCreateImage(logical_device, &image_create_info, nullptr, &image_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan image");

    VkMemoryRequirements memory_requirements{};
    vkGetImageMemoryRequirements(logical_device, image_, &memory_requirements);

    allocation_ = device_.GetMemoryManager().Allocate(memory_requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);

    status = vkBindImageMemory(logical_device, image_, allocation_.memory, allocation_.offset);
    VK_THROW_IF_FAILED(status, "Failed to bind Vulkan image memory");
}

VulkanImage::VulkanImage(VulkanDevice& device, VkImage image, uint32_t width, uint32_t height, VkFormat native_format,
    uint32_t mip_count, uint32_t array_size, ImageFlags flags)
    : Image(width, height, FromVkFormat(native_format), mip_count, array_size, flags)
    , device_(device)
    , image_(image)
    , native_format_(native_format)
{
}

VulkanImage::~VulkanImage()
{
    device_.WaitIdle();
    ReleaseDescriptors();

    VkDevice logical_device = device_.GetDevice();
    for (auto const* image_views : {&image_views_, &array_views_})
    {
        for (auto const& image_view : *image_views)
        {
            vkDestroyImageView(logical_device, image_view.second, nullptr);
        }
    }

    if (owns_image_ && image_ != VK_NULL_HANDLE)
    {
        vkDestroyImage(logical_device, image_, nullptr);
        device_.GetMemoryManager().Free(allocation_);
    }
}

VkImageView VulkanImage::GetView(ImageView const& view)
{
    return GetView(view, HasFlag(GetFlags(), ImageFlags::kCubemap) ? VK_IMAGE_VIEW_TYPE_CUBE : GetArrayViewType(),
        image_views_);
}

VkImageView VulkanImage::GetArrayView(ImageView const& view)
{
    return GetView(view, GetArrayViewType(), array_views_);
}

VkImageViewType VulkanImage::GetArrayViewType() const
{
    return GetArraySize() > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
}

VkImageView VulkanImage::GetView(ImageView const& view, VkImageViewType type, ViewMap& views)
{
    if (view.mip >= GetMipCount())
    {
        throw std::runtime_error("VulkanImage::GetView: base mip is out of range");
    }
    if (view.mip_count == 0)
    {
        throw std::runtime_error("VulkanImage::GetView: mip count must be greater than zero");
    }
    if (view.mip + view.mip_count > GetMipCount())
    {
        throw std::runtime_error("VulkanImage::GetView: mip range exceeds image mip count");
    }

    auto it = views.find(view);
    if (it != views.end())
    {
        return it->second;
    }

    VkImageView image_view = CreateImageView(view, type);
    views.emplace(view, image_view);
    return image_view;
}

VkImageView VulkanImage::CreateImageView(ImageView const& view, VkImageViewType type)
{
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    if (HasFlag(GetFlags(), ImageFlags::kDepthStencil))
    {
        aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    VkImageViewCreateInfo create_info{};
    create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    create_info.image = image_;
    create_info.viewType = type;
    create_info.format = view.srgb ? ToVkFormat(GetSrgbFormat(GetFormat())) : native_format_;
    create_info.subresourceRange.aspectMask = aspect;
    create_info.subresourceRange.baseMipLevel = view.mip;
    create_info.subresourceRange.levelCount = view.mip_count;
    create_info.subresourceRange.baseArrayLayer = 0;
    create_info.subresourceRange.layerCount = GetArraySize();

    // sRGB formats have no storage support, so an sRGB view must not inherit that usage.
    VkImageViewUsageCreateInfo usage_info{};
    usage_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO;
    usage_info.usage = ToVkImageUsage(GetFlags()) & ~VK_IMAGE_USAGE_STORAGE_BIT;
    if (view.srgb)
    {
        create_info.pNext = &usage_info;
    }

    VkImageView image_view = VK_NULL_HANDLE;
    VkResult status = vkCreateImageView(device_.GetDevice(), &create_info, nullptr, &image_view);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan image view");
    return image_view;
}

}  // namespace gpu
