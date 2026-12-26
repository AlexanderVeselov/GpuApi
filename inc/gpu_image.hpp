#pragma once

#include "gpu_types.hpp"

#include <cstddef>
#include <cstdint>

namespace gpu
{
/// Declares how an image may be used by the GPU.
enum class ImageFlags : uint32_t
{
    kNone = 0,
    /// Image can be used as a color render target.
    kRenderTarget = 1 << 0,
    /// Image can be used as a depth/stencil target.
    kDepthStencil = 1 << 1,
    /// Image can be sampled or otherwise read by shaders.
    kShaderResource = 1 << 2,
    /// Image can be read and written by shaders.
    kStorage = 1 << 3,
    /// Six-layer image sampled as a cube map (TextureCube).
    kCubemap = 1 << 4,
    /// 8-bit UNorm image that can also be viewed and rendered as its sRGB variant.
    kSrgbViews = 1 << 5
};

inline ImageFlags operator|(ImageFlags lhs, ImageFlags rhs)
{
    return static_cast<ImageFlags>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

inline ImageFlags operator&(ImageFlags lhs, ImageFlags rhs)
{
    return static_cast<ImageFlags>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

inline ImageFlags& operator|=(ImageFlags& lhs, ImageFlags rhs)
{
    lhs = lhs | rhs;
    return lhs;
}

inline bool HasFlag(ImageFlags flags, ImageFlags flag)
{
    return static_cast<uint32_t>(flags & flag) != 0;
}

/// Subresource range used when binding an image view.
struct ImageView
{
    uint32_t mip = 0;
    uint32_t mip_count = 1;
    /// Read through the sRGB variant of the format (images created with ImageFlags::kSrgbViews).
    bool srgb = false;
};

inline bool operator==(ImageView const& lhs, ImageView const& rhs)
{
    return lhs.mip == rhs.mip && lhs.mip_count == rhs.mip_count && lhs.srgb == rhs.srgb;
}

struct ImageViewHash
{
    size_t operator()(ImageView const& view) const
    {
        size_t hash = static_cast<size_t>(view.mip);
        hash ^= static_cast<size_t>(view.mip_count) + static_cast<size_t>(0x9e3779b9u)
            + (hash << 6) + (hash >> 2);
        hash ^= static_cast<size_t>(view.srgb) + static_cast<size_t>(0x9e3779b9u) + (hash << 6) + (hash >> 2);
        return hash;
    }
};

/// sRGB variant of an 8-bit or block-compressed UNorm format; other formats are returned unchanged.
inline ImageFormat GetSrgbFormat(ImageFormat format)
{
    switch (format)
    {
    case ImageFormat::kRGBA8_UNorm:
        return ImageFormat::kRGBA8_SRGB;
    case ImageFormat::kBGRA8_UNorm:
        return ImageFormat::kBGRA8_SRGB;
    case ImageFormat::kBC1_UNorm:
        return ImageFormat::kBC1_SRGB;
    case ImageFormat::kBC2_UNorm:
        return ImageFormat::kBC2_SRGB;
    case ImageFormat::kBC3_UNorm:
        return ImageFormat::kBC3_SRGB;
    default:
        return format;
    }
}

/// Backend-independent image resource.
class Image
{
  public:
    Image(uint32_t width, uint32_t height, ImageFormat format, uint32_t mip_count,
        uint32_t array_size, ImageFlags flags)
        : width_(width), height_(height), format_(format), mip_count_(mip_count),
          array_size_(array_size), flags_(flags)
    {
    }

    virtual ~Image() = default;

    uint32_t GetWidth() const
    {
        return width_;
    }
    uint32_t GetHeight() const
    {
        return height_;
    }
    ImageFormat GetFormat() const
    {
        return format_;
    }
    uint32_t GetMipCount() const
    {
        return mip_count_;
    }
    uint32_t GetArraySize() const
    {
        return array_size_;
    }
    ImageFlags GetFlags() const
    {
        return flags_;
    }

  protected:
    uint32_t width_;
    uint32_t height_;
    ImageFormat format_;
    uint32_t mip_count_;
    uint32_t array_size_;
    ImageFlags flags_;
};

} // namespace gpu
