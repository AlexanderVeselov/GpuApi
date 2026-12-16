#pragma once

#include "gpu_acceleration_structure.hpp"
#include "gpu_buffer.hpp"
#include "gpu_image.hpp"
#include "gpu_sampler.hpp"

#include <cstdint>
#include <vector>

namespace gpu
{
/// CPU-side collection of resource bindings compatible with a pipeline.
struct ImageDescriptor
{
    Image* image = nullptr;
    ImageView view = {};
};

class DescriptorSet
{
public:
    virtual ~DescriptorSet() = default;

    /// Binds a buffer to a shader register and register space.
    virtual void BindBuffer(Buffer& buffer, uint32_t binding, uint32_t space = 0) = 0;

    /// Binds the image default view to a shader register and register space.
    virtual void BindImage(Image& image, uint32_t binding, uint32_t space = 0) = 0;

    /// Binds a specific image view to a shader register and register space.
    virtual void BindImage(Image& image, ImageView const& view, uint32_t binding, uint32_t space = 0) = 0;

    /// Binds an array of image views to a shader register and register space.
    virtual void BindImageArray(std::vector<ImageDescriptor> const& images, uint32_t binding, uint32_t space = 0) = 0;

    /// Binds a ray tracing acceleration structure to a shader register and register space.
    virtual void BindAccelerationStructure(AccelerationStructure& acceleration_structure, uint32_t binding,
        uint32_t space = 0) = 0;

    /// Binds a sampler to a shader register and register space.
    virtual void BindSampler(Sampler& sampler, uint32_t binding, uint32_t space = 0) = 0;

    /// Removes all bindings from this descriptor set.
    virtual void Clear() = 0;

    /// Ignore binds of registers the pipeline layout does not use, instead of throwing. Lets one
    /// list of binds serve pipelines whose shaders read only part of the resources.
    void SetSkipMissingBindings(bool skip) { skip_missing_bindings_ = skip; }

protected:
    bool skip_missing_bindings_ = false;
};

}  // namespace gpu
