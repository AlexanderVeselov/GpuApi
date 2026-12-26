#pragma once

#include "../common/shader_reflection.hpp"
#include "d3d12_common.hpp"

#include <dxcapi.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gpu
{
constexpr char const* kVertexShaderProfile = "vs_6_0";
constexpr char const* kPixelShaderProfile = "ps_6_0";
constexpr char const* kComputeShaderProfile = "cs_6_5";

struct D3D12Shader
{
    ComPtr<IDxcBlob> dxc_blob;
    ShaderReflection reflection;
};

/// Compiles HLSL with DXC. A shader is compiled again only when its source, an include, the
/// arguments or DXC change: compiled shaders stay in memory, and in the cache directory if one is set.
class D3D12ShaderManager
{
public:
    D3D12ShaderManager(char const* shader_path);
    void SetShaderPath(char const* shader_path);
    void SetCachePath(char const* cache_path);
    D3D12Shader CompileShader(char const* filename, char const* entry_point, char const* shader_profile,
        std::vector<char const*> const& definitions = std::vector<char const*>(),
        char const* root_constants_name = "g_RootConstants");
    /// Compiles the shader path's .vs, .ps and .cs files that are not cached yet on several threads.
    /// CompileShader reports the errors of the files that fail.
    void PrecompileShaders();

private:
    /// DXC objects serve one thread at a time.
    struct Compiler
    {
        Compiler();

        ComPtr<IDxcUtils> utils;
        ComPtr<IDxcCompiler3> compiler;
        ComPtr<IDxcIncludeHandler> include_handler;
    };

    struct Request
    {
        std::string filename;
        std::string root_constants_name;
        std::wstring source_path;
        std::vector<std::wstring> arguments;
        /// Names the shader and its arguments, whatever the source contains.
        std::string cache_name;
        /// Hash of everything the result depends on.
        uint64_t key = 0;
        uint64_t source_size = 0;
        bool cacheable = false;
    };

    struct CachedShader
    {
        uint64_t key = 0;
        D3D12Shader shader;
    };

    Request MakeRequest(char const* filename, char const* entry_point, char const* shader_profile,
        std::vector<char const*> const& definitions, char const* root_constants_name) const;
    bool FindShader(Compiler& compiler, Request const& request, D3D12Shader& shader);
    D3D12Shader CompileRequest(Compiler& compiler, Request const& request);
    bool LoadFromDisk(Compiler& compiler, Request const& request, D3D12Shader& shader) const;
    void SaveToDisk(Request const& request, IDxcBlob& dxil, IDxcBlob& reflection) const;
    void Remember(Request const& request, D3D12Shader const& shader);

private:
    std::string shader_path_;
    std::string cache_path_;
    Compiler compiler_;
    uint64_t compiler_version_ = 0;

    std::mutex shaders_mutex_;
    std::unordered_map<std::string, CachedShader> shaders_;
};

}  // namespace gpu
