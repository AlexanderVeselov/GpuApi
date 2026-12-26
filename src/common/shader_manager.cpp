#include "shader_manager.hpp"
#include "utils.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace gpu
{
namespace
{
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

void Check(HRESULT result, std::string const& action)
{
    if (FAILED(result))
    {
        throw std::runtime_error("ShaderManager: failed to " + action + ": "
            + std::system_category().message(result));
    }
}

/// FNV-1a.
class Hasher
{
public:
    void Add(void const* data, size_t size)
    {
        auto const* bytes = static_cast<uint8_t const*>(data);
        for (size_t i = 0; i < size; ++i)
        {
            value_ = (value_ ^ bytes[i]) * 0x100000001b3ull;
        }
    }

    void Add(uint64_t value) { Add(&value, sizeof(value)); }

    /// The length separates neighboring strings.
    template <class Char>
    void Add(std::basic_string<Char> const& string)
    {
        Add(uint64_t(string.size()));
        Add(string.data(), string.size() * sizeof(Char));
    }

    uint64_t Get() const { return value_; }

private:
    uint64_t value_ = 0xcbf29ce484222325ull;
};

std::string ToHex(uint64_t value)
{
    char text[17] = {};
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

bool ReadFile(fs::path const& path, std::string& content)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return false;
    }

    content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad();
}

/// Hashes a source file and the files it includes. Includes inside of inactive preprocessor blocks
/// count too, which at most compiles a shader once more than needed. Returns false when the
/// included files are not known without preprocessing: the shader must not be cached then.
bool HashSource(fs::path const& path, fs::path const& include_path, std::set<fs::path>& visited, Hasher& hasher,
    uint64_t& source_size)
{
    if (!visited.insert(path.lexically_normal()).second)
    {
        return true;
    }

    std::string source;
    if (!ReadFile(path, source))
    {
        return false;
    }
    hasher.Add(source);
    source_size += source.size();

    std::string_view const text = source;
    for (size_t line_begin = 0; line_begin < text.size();)
    {
        size_t line_end = text.find('\n', line_begin);
        line_end = line_end == std::string_view::npos ? text.size() : line_end;
        std::string_view line = text.substr(line_begin, line_end - line_begin);
        line_begin = line_end + 1;

        auto skip_spaces = [&line] { line.remove_prefix((std::min)(line.find_first_not_of(" \t"), line.size())); };
        skip_spaces();
        if (line.empty() || line.front() != '#')
        {
            continue;
        }
        line.remove_prefix(1);
        skip_spaces();
        constexpr std::string_view kInclude = "include";
        if (line.substr(0, kInclude.size()) != kInclude)
        {
            continue;
        }
        line.remove_prefix(kInclude.size());
        skip_spaces();

        size_t const name_end = line.empty() ? std::string_view::npos : line.find(line.front() == '<' ? '>' : '"', 1);
        if (name_end == std::string_view::npos || (line.front() != '"' && line.front() != '<'))
        {
            return false;
        }

        std::string const name(line.substr(1, name_end - 1));
        fs::path include = path.parent_path() / name;
        std::error_code error;
        if (!fs::exists(include, error))
        {
            include = include_path / name;
        }
        if (!HashSource(include, include_path, visited, hasher, source_size))
        {
            return false;
        }
    }

    return true;
}

/// Loads DXC from the directory of this module. dxcompiler.dll looks for dxil.dll, which signs the
/// shaders, by name and only while it is loaded itself; in a plugin that search misses the plugin's
/// directory. Users of GpuApi therefore delay-load dxcompiler.dll (CMakeLists.txt), and dxil.dll goes first.
void LoadDxc()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleW(L"dxcompiler.dll")
        && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&LoadDxc), &module))
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        for (wchar_t const* name : {L"dxil.dll", L"dxcompiler.dll"})
        {
            LoadLibraryExW((fs::path(path).parent_path() / name).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
    }

    // Finds the loaded module, or a dxcompiler.dll elsewhere on the search path.
    if (!LoadLibraryW(L"dxcompiler.dll"))
    {
        throw std::runtime_error("ShaderManager: dxcompiler.dll was not found");
    }
}

uint64_t GetCompilerVersion(IDxcCompiler3& compiler)
{
    Hasher hasher;
    ComPtr<IDxcVersionInfo> version;
    if (SUCCEEDED(compiler.QueryInterface(IID_PPV_ARGS(&version))))
    {
        UINT32 major = 0;
        UINT32 minor = 0;
        version->GetVersion(&major, &minor);
        hasher.Add(uint64_t(major) << 32 | minor);
    }

    ComPtr<IDxcVersionInfo2> commit;
    if (SUCCEEDED(compiler.QueryInterface(IID_PPV_ARGS(&commit))))
    {
        UINT32 commit_count = 0;
        char* commit_hash = nullptr;
        if (SUCCEEDED(commit->GetCommitInfo(&commit_count, &commit_hash)) && commit_hash)
        {
            hasher.Add(std::string(commit_hash));
            CoTaskMemFree(commit_hash);
        }
    }

    return hasher.Get();
}

/// A cache file: this header, the code and DXC's reflection, if it is separate.
struct CacheFileHeader
{
    static constexpr char kMagic[8] = {'G', 'P', 'U', 'D', 'X', 'I', 'L', '1'};

    char magic[8] = {};
    uint64_t key = 0;
    uint64_t content_hash = 0;
    uint32_t code_size = 0;
    uint32_t reflection_size = 0;
};

}  // namespace

ShaderManager::Compiler::Compiler()
{
    LoadDxc();
    Check(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils)), "create the DXC utilities");
    Check(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)), "create the DXC compiler");
    Check(utils->CreateDefaultIncludeHandler(&include_handler), "create the DXC include handler");
}

ShaderManager::ShaderManager(ShaderTarget target)
    : target_(std::move(target)), compiler_version_(GetCompilerVersion(*compiler_.compiler.Get()))
{
}

void ShaderManager::SetShaderPath(char const* shader_path)
{
    shader_path_ = shader_path ? shader_path : "";
}

void ShaderManager::SetCachePath(char const* cache_path)
{
    cache_path_ = cache_path ? cache_path : "";
}

CompiledShader ShaderManager::CompileShader(char const* filename, char const* entry_point, char const* shader_profile,
    std::vector<char const*> const& definitions, char const* root_constants_name)
{
    Request const request = MakeRequest(filename, entry_point, shader_profile, definitions, root_constants_name);
    CompiledShader shader;
    if (!FindShader(compiler_, request, shader))
    {
        shader = CompileRequest(compiler_, request);
    }
    return shader;
}

void ShaderManager::PrecompileShaders()
{
    std::vector<Request> requests;
    std::error_code error;
    for (fs::directory_iterator it(shader_path_, error), end; !error && it != end; it.increment(error))
    {
        std::string const extension = it->path().extension().string();
        char const* const profile = extension == ".vs" ? kVertexShaderProfile
            : extension == ".ps"                       ? kPixelShaderProfile
            : extension == ".cs"                       ? kComputeShaderProfile
                                                       : nullptr;
        if (!profile)
        {
            continue;
        }

        Request request = MakeRequest(it->path().filename().string().c_str(), "main", profile, {}, "g_RootConstants");
        CompiledShader shader;
        if (request.cacheable && !FindShader(compiler_, request, shader))
        {
            requests.push_back(std::move(request));
        }
    }
    if (requests.empty())
    {
        return;
    }

    // The largest shaders first, so that none of them is left for the end.
    std::sort(requests.begin(), requests.end(),
        [](Request const& lhs, Request const& rhs) { return lhs.source_size > rhs.source_size; });

    std::atomic<size_t> next_request{0};
    auto compile = [&](Compiler& compiler)
    {
        for (size_t index = next_request++; index < requests.size(); index = next_request++)
        {
            try
            {
                CompileRequest(compiler, requests[index]);
            }
            catch (...)
            {
                // The shader stays uncached: CompileShader compiles it again and throws the error.
            }
        }
    };

    size_t const kMaxThreads = 8;
    size_t const thread_count =
        (std::min)({requests.size(), kMaxThreads, size_t((std::max)(1u, std::thread::hardware_concurrency()))});
    std::vector<std::thread> threads;
    try
    {
        for (size_t i = 1; i < thread_count; ++i)
        {
            threads.emplace_back(
                [&compile]
                {
                    try
                    {
                        Compiler compiler;
                        compile(compiler);
                    }
                    catch (...)
                    {
                        // Without its compiler this thread leaves the shaders to the others.
                    }
                });
        }
    }
    catch (std::system_error const&)
    {
        // The threads that did start and this one compile everything.
    }
    compile(compiler_);
    for (std::thread& thread : threads)
    {
        thread.join();
    }
}

ShaderManager::Request ShaderManager::MakeRequest(char const* filename, char const* entry_point,
    char const* shader_profile, std::vector<char const*> const& definitions, char const* root_constants_name) const
{
    Request request;
    request.filename = filename;
    request.root_constants_name = root_constants_name;

    fs::path source_path = filename;
    if (!shader_path_.empty() && source_path.is_relative())
    {
        source_path = fs::path(shader_path_) / source_path;
    }
    request.source_path = source_path.wstring();

    std::vector<std::wstring>& arguments = request.arguments;
    arguments = {L"-E", StringToWstring(entry_point), L"-T", StringToWstring(shader_profile)};
    arguments.insert(arguments.end(), target_.arguments.begin(), target_.arguments.end());
    for (char const* definition : definitions)
    {
        arguments.push_back(L"-D");
        arguments.push_back(StringToWstring(definition));
    }
    arguments.push_back(DXC_ARG_WARNINGS_ARE_ERRORS);
#ifndef NDEBUG
    arguments.push_back(DXC_ARG_DEBUG);
    arguments.push_back(DXC_ARG_OPTIMIZATION_LEVEL0);
    arguments.insert(arguments.end(), target_.debug_arguments.begin(), target_.debug_arguments.end());
#endif

    Hasher name_hasher;
    name_hasher.Add(request.root_constants_name);
    name_hasher.Add(std::string(filename));
    for (std::wstring const& argument : arguments)
    {
        name_hasher.Add(argument);
    }
    request.cache_name = source_path.filename().string() + "." + ToHex(name_hasher.Get()) + "." + target_.name;

    // The include path changes only where the included files are read from, and their content is in the key.
    if (!shader_path_.empty())
    {
        arguments.push_back(L"-I");
        arguments.push_back(fs::path(shader_path_).wstring());
    }

    Hasher key_hasher;
    key_hasher.Add(compiler_version_);
    key_hasher.Add(name_hasher.Get());
    std::set<fs::path> visited;
    request.cacheable = HashSource(source_path, shader_path_, visited, key_hasher, request.source_size);
    request.key = key_hasher.Get();
    return request;
}

bool ShaderManager::FindShader(Compiler& compiler, Request const& request, CompiledShader& shader)
{
    if (!request.cacheable)
    {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(shaders_mutex_);
        auto it = shaders_.find(request.cache_name);
        if (it != shaders_.end() && it->second.key == request.key)
        {
            shader = it->second.shader;
            return true;
        }
    }

    if (!LoadFromDisk(compiler, request, shader))
    {
        return false;
    }
    Remember(request, shader);
    return true;
}

CompiledShader ShaderManager::CompileRequest(Compiler& compiler, Request const& request)
{
    ComPtr<IDxcBlobEncoding> dxc_source;
    Check(compiler.utils->LoadFile(request.source_path.c_str(), nullptr, &dxc_source), "read " + request.filename);

    DxcBuffer shader_source = {};
    shader_source.Ptr = dxc_source->GetBufferPointer();
    shader_source.Size = dxc_source->GetBufferSize();

    std::vector<LPCWSTR> arguments;
    for (std::wstring const& argument : request.arguments)
    {
        arguments.push_back(argument.c_str());
    }

    ComPtr<IDxcResult> dxc_result;
    Check(compiler.compiler->Compile(&shader_source, arguments.data(), static_cast<UINT32>(arguments.size()),
              compiler.include_handler.Get(), IID_PPV_ARGS(&dxc_result)),
        "compile " + request.filename);

    // Check compilation result
    ComPtr<IDxcBlobUtf8> dxc_error;
    dxc_result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&dxc_error), nullptr);
    if (dxc_error && dxc_error->GetStringLength() > 0)
    {
        std::string error_message = "Failed to compile " + request.filename + ":\n";
        error_message += dxc_error->GetStringPointer();
        throw std::runtime_error(error_message.c_str());
    }

    CompiledShader shader;
    ComPtr<IDxcBlob> reflection;
    Check(dxc_result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&shader.code), nullptr), "get the code of " + request.filename);
    if (target_.separate_reflection)
    {
        Check(dxc_result->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&reflection), nullptr),
            "get the reflection of " + request.filename);
    }
    shader.reflection = target_.build_reflection(*compiler.utils.Get(), *shader.code.Get(), reflection.Get(),
        request.root_constants_name.c_str());

    if (request.cacheable)
    {
        SaveToDisk(request, *shader.code.Get(), reflection.Get());
        Remember(request, shader);
    }
    return shader;
}

bool ShaderManager::LoadFromDisk(Compiler& compiler, Request const& request, CompiledShader& shader) const
{
    std::string content;
    if (cache_path_.empty() || !ReadFile(fs::path(cache_path_) / request.cache_name, content))
    {
        return false;
    }

    CacheFileHeader header;
    if (content.size() < sizeof(header))
    {
        return false;
    }
    std::memcpy(&header, content.data(), sizeof(header));
    char const* const code_data = content.data() + sizeof(header);
    size_t const data_size = content.size() - sizeof(header);
    if (std::memcmp(header.magic, CacheFileHeader::kMagic, sizeof(header.magic)) != 0 || header.key != request.key
        || uint64_t(header.code_size) + header.reflection_size != data_size
        || (header.reflection_size != 0) != target_.separate_reflection)
    {
        return false;
    }
    Hasher hasher;
    hasher.Add(code_data, data_size);
    if (hasher.Get() != header.content_hash)
    {
        return false;
    }

    ComPtr<IDxcBlobEncoding> code;
    ComPtr<IDxcBlobEncoding> reflection;
    Check(compiler.utils->CreateBlob(code_data, header.code_size, DXC_CP_ACP, &code), "copy cached code");
    if (target_.separate_reflection)
    {
        Check(compiler.utils->CreateBlob(code_data + header.code_size, header.reflection_size, DXC_CP_ACP, &reflection),
            "copy a cached reflection");
    }
    shader.code = code;
    shader.reflection = target_.build_reflection(*compiler.utils.Get(), *code.Get(), reflection.Get(),
        request.root_constants_name.c_str());
    return true;
}

void ShaderManager::SaveToDisk(Request const& request, IDxcBlob& code, IDxcBlob* reflection) const
{
    if (cache_path_.empty())
    {
        return;
    }

    CacheFileHeader header;
    std::memcpy(header.magic, CacheFileHeader::kMagic, sizeof(header.magic));
    header.key = request.key;
    header.code_size = static_cast<uint32_t>(code.GetBufferSize());
    header.reflection_size = reflection ? static_cast<uint32_t>(reflection->GetBufferSize()) : 0;
    Hasher hasher;
    hasher.Add(code.GetBufferPointer(), code.GetBufferSize());
    if (reflection)
    {
        hasher.Add(reflection->GetBufferPointer(), reflection->GetBufferSize());
    }
    header.content_hash = hasher.Get();

    // Written aside and renamed: another process never reads a partial file. Without the file the
    // next run compiles the shader again, so a failure needs no report.
    std::error_code error;
    fs::path const path = fs::path(cache_path_) / request.cache_name;
    fs::path temporary_path = path;
    temporary_path += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    fs::create_directories(cache_path_, error);
    bool written = false;
    {
        std::ofstream file(temporary_path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<char const*>(&header), sizeof(header));
        file.write(static_cast<char const*>(code.GetBufferPointer()), code.GetBufferSize());
        if (reflection)
        {
            file.write(static_cast<char const*>(reflection->GetBufferPointer()), reflection->GetBufferSize());
        }
        file.close();
        written = !file.fail();
    }
    if (written)
    {
        fs::rename(temporary_path, path, error);
    }
    if (!written || error)
    {
        fs::remove(temporary_path, error);
    }
}

void ShaderManager::Remember(Request const& request, CompiledShader const& shader)
{
    std::lock_guard<std::mutex> lock(shaders_mutex_);
    shaders_[request.cache_name] = {request.key, shader};
}

}  // namespace gpu
