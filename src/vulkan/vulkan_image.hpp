#pragma once

#include "gpu_image.hpp"
#include "vulkan_descriptor_resource.hpp"
#include "vulkan_memory_manager.hpp"

#include <vulkan/vulkan.h>

#include <unordered_map>

namespace gpu
{
class VulkanDevice;

class VulkanImage final
    : public Image
    , public VulkanDescriptorResource
{
public:
    VulkanImage(VulkanDevice& device, uint32_t width, uint32_t height, ImageFormat format, uint32_t mip_count,
        uint32_t array_size, ImageFlags flags);

    VulkanImage(VulkanDevice& device, VkImage image, uint32_t width, uint32_t height, VkFormat native_format,
        uint32_t mip_count, uint32_t array_size, ImageFlags flags);

    ~VulkanImage() override;

    VkImage GetImage() const { return image_; }
    /// For sampling: a cube map is viewed as a cube.
    VkImageView GetView(ImageView const& view);
    /// For rendering and storage: a cube map is viewed as an array of its faces.
    VkImageView GetArrayView(ImageView const& view);

    /// The layout after the barriers recorded so far.
    ImageLayout GetLayout() const { return layout_; }
    void SetLayout(ImageLayout layout) { layout_ = layout; }

private:
    using ViewMap = std::unordered_map<ImageView, VkImageView, ImageViewHash>;

    VkImageViewType GetArrayViewType() const;
    VkImageView GetView(ImageView const& view, VkImageViewType type, ViewMap& views);
    VkImageView CreateImageView(ImageView const& view, VkImageViewType type);

private:
    VulkanDevice& device_;
    VkImage image_ = VK_NULL_HANDLE;
    VulkanAllocation allocation_;
    VkFormat native_format_ = VK_FORMAT_UNDEFINED;
    ViewMap image_views_;
    ViewMap array_views_;
    ImageLayout layout_ = ImageLayout::kUndefined;
    bool owns_image_ = false;
};

/// Texels along each side of a compressed block, or 1, and the bytes of a block.
struct FormatBlock
{
    uint32_t size = 1;
    uint32_t bytes = 0;
};

FormatBlock GetFormatBlock(ImageFormat format);
VkFormat ToVkFormat(ImageFormat format);
ImageFormat FromVkFormat(VkFormat format);
VkImageLayout ToVkImageLayout(ImageLayout layout, bool is_depth);
bool IsDepthImage(Image const& image);

}  // namespace gpu
