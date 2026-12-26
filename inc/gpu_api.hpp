#pragma once

#include "gpu_types.hpp"

namespace gpu
{
/// Selects the backend implementation used by the RHI.
enum class ApiType
{
    kD3D12,
    kVulkan,
    kCount
};

/// Entry point for creating backend devices.
class Api
{
  public:
    virtual ~Api() = default;

    /// Creates an API object for the selected backend. The returned object is owned by the caller.
    static Api* Create(ApiType api_type);

    /// Creates a logical GPU device for this backend.
    virtual DevicePtr CreateDevice() = 0;

    /// Sets the root directory used to load shaders and resolve shader includes.
    virtual void SetShaderPath(char const* shader_path) = 0;

    /// Sets the directory that keeps compiled shaders between runs, created when needed. A shader is
    /// compiled again when its source, an include, the arguments or the compiler change. Empty, the
    /// default, keeps compiled shaders in memory only. The Vulkan backend ignores it.
    virtual void SetShaderCachePath(char const* /*cache_path*/) {}

    /// Compiles every .vs, .ps and .cs file of the shader path that is not cached yet on several
    /// threads, with the entry point "main" and the default root constants name. Pipelines created
    /// afterwards find their shaders compiled. The Vulkan backend ignores it.
    virtual void PrecompileShaders() {}
};

} // namespace gpu
