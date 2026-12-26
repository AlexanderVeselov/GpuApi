// Runs the same GpuApi code on both backends and compares what the GPU produced.
//
// GpuApiTests [--d3d12 | --vulkan] [--window] [name...]
//   --window   also present to a window while it is resized and minimized
//   name       run only the tests whose names contain one of these

#include "gpu_api.hpp"
#include "gpu_buffer.hpp"
#include "gpu_command_buffer.hpp"
#include "gpu_descriptor_set.hpp"
#include "gpu_device.hpp"
#include "gpu_image.hpp"
#include "gpu_pipeline.hpp"
#include "gpu_queue.hpp"
#include "gpu_swapchain.hpp"

#include "d3d12/d3d12_buffer.hpp"
#include "d3d12/d3d12_command_buffer.hpp"
#include "d3d12/d3d12_device.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace gpu;

namespace
{
using Values = std::vector<float>;

struct Vertex
{
    float position[3];
    float color[4];
};

void Require(bool condition, std::string const& message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

double Seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

class Backend
{
public:
    explicit Backend(ApiType type) : type_(type), api_(Api::Create(type))
    {
        api_->SetShaderPath(GPU_API_TEST_SHADERS);
        device_ = api_->CreateDevice();
        queue_ = &device_->GetQueue(QueueType::kGraphics);
    }

    ApiType Type() const { return type_; }
    Device& Dev() { return *device_; }
    Queue& Graphics() { return *queue_; }

    void Run(std::function<void(CommandBuffer&)> const& record)
    {
        CommandBufferPtr commands = queue_->CreateCommandBuffer();
        record(*commands);
        queue_->Submit(std::move(commands));
        queue_->WaitIdle();
    }

    template <class T>
    BufferPtr MakeBuffer(std::vector<T> const& data, BufferFlags flags, uint32_t stride = sizeof(T))
    {
        size_t const size = data.size() * sizeof(T);
        BufferPtr upload = device_->CreateBuffer(size, stride, BufferFlags::kCpuAccess);
        std::memcpy(upload->Map(), data.data(), size);
        upload->Unmap();
        BufferPtr buffer = device_->CreateBuffer(size, stride, flags);
        Run([&](CommandBuffer& commands) { commands.CopyBuffer(upload, 0, buffer, 0, size); });
        return buffer;
    }

    BufferPtr MakeOutput(size_t float4_count)
    {
        return device_->CreateBuffer(float4_count * 16, 16, BufferFlags::kStorage | BufferFlags::kShaderResource);
    }

    Values Read(BufferPtr const& buffer)
    {
        size_t const size = static_cast<size_t>(buffer->GetSize());
        Values values(size / sizeof(float));
        if (type_ == ApiType::kVulkan)
        {
            // CPU-accessible Vulkan memory works in both directions.
            BufferPtr readback = device_->CreateBuffer(size, 4, BufferFlags::kCpuAccess);
            Run([&](CommandBuffer& commands) { commands.CopyBuffer(buffer, 0, readback, 0, size); });
            std::memcpy(values.data(), readback->Map(), size);
            readback->Unmap();
            return values;
        }

        D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc = {1, 0};
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> readback;
        Require(SUCCEEDED(static_cast<D3D12Device&>(*device_).GetD3D12Device()->CreateCommittedResource(&heap,
                    D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))),
            "readback buffer");
        Run([&](CommandBuffer& commands)
            {
                static_cast<D3D12CommandBuffer&>(commands).GetCommandList()->CopyBufferRegion(readback.Get(), 0,
                    static_cast<D3D12Buffer&>(*buffer).GetResource(), 0, size);
            });
        void* data = nullptr;
        Require(SUCCEEDED(readback->Map(0, nullptr, &data)), "readback map");
        std::memcpy(values.data(), data, size);
        return values;
    }

    /// Samples image, which is in the shader read layout, at the texel centers of a width x height grid.
    Values ReadImage(Image& image, uint32_t width, uint32_t height, float lod = 0.0f, ImageView const* view = nullptr,
        SamplerDesc const* sampler = nullptr, float gradient = 0.0f)
    {
        struct Constants
        {
            uint32_t size[2];
            float lod;
            float gradient;
        } const constants = {{width, height}, lod, gradient};
        ImageView full;
        full.mip_count = image.GetMipCount();
        SamplerDesc nearest;
        nearest.min_filter = nearest.mag_filter = SamplerFilter::kNearest;

        ComputePipelinePtr pipeline = device_->CreateComputePipeline("read_texture.cs");
        DescriptorSetPtr set = pipeline->CreateDescriptorSet();
        BufferPtr output = MakeOutput(width * height);
        set->BindImage(image, view ? *view : full, 0);
        set->BindSampler(*device_->GetSampler(sampler ? *sampler : nearest), 1);
        set->BindBuffer(*output, 2);
        Run([&](CommandBuffer& commands)
            {
                commands.BindPipeline(pipeline);
                commands.BindDescriptorSet(set);
                commands.SetRootConstants(&constants, sizeof(constants));
                commands.Dispatch(width, height, 1);
            });
        return Read(output);
    }

    Values ReadCube(Image& image)
    {
        ComputePipelinePtr pipeline = device_->CreateComputePipeline("read_cube.cs");
        DescriptorSetPtr set = pipeline->CreateDescriptorSet();
        BufferPtr output = MakeOutput(6);
        SamplerDesc nearest;
        nearest.min_filter = nearest.mag_filter = SamplerFilter::kNearest;
        set->BindImage(image, 0);
        set->BindSampler(*device_->GetSampler(nearest), 1);
        set->BindBuffer(*output, 2);
        Run([&](CommandBuffer& commands)
            {
                commands.BindPipeline(pipeline);
                commands.BindDescriptorSet(set);
                commands.Dispatch(1, 1, 1);
            });
        return Read(output);
    }

private:
    ApiType type_;
    std::unique_ptr<Api> api_;
    DevicePtr device_;
    Queue* queue_ = nullptr;
};

std::vector<uint8_t> Noise(size_t size, uint32_t seed)
{
    std::vector<uint8_t> data(size);
    for (uint8_t& value : data)
    {
        seed = seed * 1664525u + 1013904223u;
        value = static_cast<uint8_t>(seed >> 24);
    }
    return data;
}

void Append(Values& values, Values const& more)
{
    values.insert(values.end(), more.begin(), more.end());
}

Values TestLayout(Backend& backend)
{
    struct Params
    {
        float bias[3] = {1.0f, 2.0f, 3.0f};
        float factor = 0.5f;
        float pair[2] = {7.0f, 8.0f};
        uint32_t count = 9;
        uint32_t padding = 0;
    };
    std::vector<float> items(8 * 5);
    for (size_t i = 0; i < items.size(); ++i)
    {
        items[i] = float(i);
    }
    BufferPtr params_buffer = backend.MakeBuffer(std::vector<Params>(1), BufferFlags::kConstant);
    BufferPtr items_buffer = backend.MakeBuffer(items, BufferFlags::kShaderResource, 20);
    BufferPtr output = backend.MakeOutput(16);
    ComputePipelinePtr pipeline = backend.Dev().CreateComputePipeline("layout.cs");
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    set->BindBuffer(*params_buffer, 0);
    set->BindBuffer(*items_buffer, 1);
    set->BindBuffer(*output, 2);
    struct
    {
        float scale = 2.0f;
        uint32_t offset = 1;
    } const constants;
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.BindPipeline(pipeline);
            commands.SetRootConstants(&constants.scale, 4, 0);
            commands.SetRootConstants(&constants.offset, 4, 4);
            commands.BindDescriptorSet(set);
            commands.Dispatch(8, 1, 1);
        });
    Values const values = backend.Read(output);
    Require(values[0] == 5 * 2 + 1 && values[3] == 8 && values[4] == 4.5f && values[7] == 9, "wrong packing");
    Require(values[56] == 1 && values[57] == 2 && values[59] == 0 && values[60] == 0, "reads out of bounds are not zero");
    return values;
}

Values TestTextureFormats(Backend& backend)
{
    struct Case
    {
        ImageFormat format;
        uint32_t block;
        uint32_t bytes;
        uint32_t width;
        uint32_t height;
    };
    Values values;
    for (Case const& test : {Case{ImageFormat::kRGBA8_UNorm, 1, 4, 13, 7}, Case{ImageFormat::kRGBA8_SRGB, 1, 4, 16, 16},
             Case{ImageFormat::kBGRA8_UNorm, 1, 4, 16, 8}, Case{ImageFormat::kBC1_UNorm, 4, 8, 32, 16},
             Case{ImageFormat::kBC1_SRGB, 4, 8, 16, 16}, Case{ImageFormat::kBC2_UNorm, 4, 16, 16, 16},
             Case{ImageFormat::kBC3_UNorm, 4, 16, 16, 32}, Case{ImageFormat::kBC3_SRGB, 4, 16, 16, 16}})
    {
        uint32_t const mips = 1 + uint32_t(std::log2((std::max)(test.width, test.height)));
        ImagePtr image = backend.Dev().CreateImage(test.width, test.height, test.format, ImageFlags::kShaderResource,
            mips);
        backend.Run(
            [&](CommandBuffer& commands)
            {
                commands.TransitionBarrier(image, ImageLayout::kUndefined, ImageLayout::kCopyDst);
                for (uint32_t mip = 0; mip < mips; ++mip)
                {
                    uint32_t const width = (std::max)(1u, test.width >> mip);
                    uint32_t const height = (std::max)(1u, test.height >> mip);
                    size_t const size = size_t((width + test.block - 1) / test.block)
                        * ((height + test.block - 1) / test.block) * test.bytes;
                    commands.UploadImage(image, Noise(size, mip + 1).data(), size, mip);
                }
                commands.TransitionBarrier(image, ImageLayout::kCopyDst, ImageLayout::kShaderRead);
            });
        for (uint32_t mip = 0; mip < mips; ++mip)
        {
            Append(values, backend.ReadImage(*image, (std::max)(1u, test.width >> mip),
                (std::max)(1u, test.height >> mip), float(mip)));
        }
    }
    return values;
}

Values TestLargeUpload(Backend& backend)
{
    // More than an upload page: 2048 x 2048 x 8 bytes.
    uint32_t const size = 2048;
    std::vector<uint16_t> texels(size_t(size) * size * 4);
    for (size_t i = 0; i < texels.size(); ++i)
    {
        texels[i] = uint16_t(0x3000 + (i / 4 / size) % 0xc00);  // Half floats that depend on the row.
    }
    ImagePtr image = backend.Dev().CreateImage(size, size, ImageFormat::kRGBA16_Float, ImageFlags::kShaderResource);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier(image, ImageLayout::kUndefined, ImageLayout::kCopyDst);
            commands.UploadImage(image, texels.data(), texels.size() * 2);
            commands.TransitionBarrier(image, ImageLayout::kCopyDst, ImageLayout::kShaderRead);
        });
    Values const values = backend.ReadImage(*image, 2, 1024);
    for (size_t row = 1; row < 1024; ++row)
    {
        Require(values[row * 8] > values[row * 8 - 8], "rows are out of order");
    }
    bool threw = false;
    try
    {
        backend.Run([&](CommandBuffer& commands) { commands.UploadImage(image, texels.data(), 1024); });
    }
    catch (std::exception const&)
    {
        threw = true;
    }
    Require(threw, "too little data was accepted");
    return values;
}

Values TestCubemap(Backend& backend)
{
    Values values;
    ImagePtr uploaded = backend.Dev().CreateImage(4, 4, ImageFormat::kRGBA8_UNorm,
        ImageFlags::kShaderResource | ImageFlags::kCubemap, 1, 6);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier(uploaded, ImageLayout::kUndefined, ImageLayout::kCopyDst);
            for (uint32_t face = 0; face < 6; ++face)
            {
                commands.UploadImage(uploaded, Noise(64, 100 + face).data(), 64, 0, face);
            }
            commands.TransitionBarrier(uploaded, ImageLayout::kCopyDst, ImageLayout::kShaderRead);
        });
    Append(values, backend.ReadCube(*uploaded));

    // Render target and storage views of a cube map are 2D arrays.
    ImagePtr written = backend.Dev().CreateImage(4, 4, ImageFormat::kRGBA8_UNorm,
        ImageFlags::kShaderResource | ImageFlags::kStorage | ImageFlags::kRenderTarget | ImageFlags::kCubemap, 1, 6);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier(written, ImageLayout::kUndefined, ImageLayout::kRenderTarget);
            commands.ClearImage(written, 0.25f, 0.5f, 0.75f, 1.0f);
            commands.TransitionBarrier(written, ImageLayout::kRenderTarget, ImageLayout::kShaderRead);
        });
    Append(values, backend.ReadCube(*written));

    ComputePipelinePtr pipeline = backend.Dev().CreateComputePipeline("write_array.cs");
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    set->BindImage(*written, 0);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier(written, ImageLayout::kShaderRead, ImageLayout::kShaderReadWrite);
            commands.BindPipeline(pipeline);
            commands.BindDescriptorSet(set);
            commands.Dispatch(1, 1, 6);
            commands.StorageBarrier(written);
            commands.TransitionBarrier(written, ImageLayout::kShaderReadWrite, ImageLayout::kShaderRead);
        });
    Append(values, backend.ReadCube(*written));
    return values;
}

Values TestSamplers(Backend& backend)
{
    ImagePtr image = backend.Dev().CreateImage(8, 8, ImageFormat::kRGBA8_UNorm, ImageFlags::kShaderResource, 4);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier(image, ImageLayout::kUndefined, ImageLayout::kCopyDst);
            for (uint32_t mip = 0; mip < 4; ++mip)
            {
                size_t const size = size_t(8 >> mip) * (8 >> mip) * 4;
                std::vector<uint8_t> texels = Noise(size, 7 + mip);
                for (size_t i = 0; i < size; i += 4)
                {
                    texels[i] = uint8_t(mip * 80);  // Red tells the mip.
                }
                commands.UploadImage(image, texels.data(), size, mip);
            }
            commands.TransitionBarrier(image, ImageLayout::kCopyDst, ImageLayout::kShaderRead);
        });
    Values values;
    for (int filters = 0; filters < 4; ++filters)
    {
        for (uint32_t anisotropy : {1u, 8u, 64u})
        {
            SamplerDesc sampler;
            sampler.min_filter = filters & 1 ? SamplerFilter::kLinear : SamplerFilter::kNearest;
            sampler.mag_filter = filters & 2 ? SamplerFilter::kLinear : SamplerFilter::kNearest;
            sampler.max_anisotropy = anisotropy;
            sampler.address_u = SamplerAddressMode::kClampToEdge;
            if (anisotropy == 1)
            {
                // Drivers disagree about anisotropic filtering at an explicit LOD.
                Append(values, backend.ReadImage(*image, 5, 5, 0.6f, nullptr, &sampler));
                Append(values, backend.ReadImage(*image, 5, 5, 1.3f, nullptr, &sampler));
            }
            Append(values, backend.ReadImage(*image, 5, 5, 0.0f, nullptr, &sampler, 0.3f));
        }
    }
    return values;
}

Values TestBindless(Backend& backend)
{
    // More images than a Vulkan driver allows memory allocations (4096 on most).
    std::vector<ImagePtr> images;
    std::vector<ImageDescriptor> descriptors;
    for (uint32_t i = 0; i < 5000; ++i)
    {
        images.push_back(backend.Dev().CreateImage(4, 4, ImageFormat::kRGBA8_UNorm, ImageFlags::kShaderResource));
    }
    backend.Run(
        [&](CommandBuffer& commands)
        {
            std::vector<ImagePtr> const used(images.end() - 64, images.end());
            commands.TransitionBarrier(used, ImageLayout::kUndefined, ImageLayout::kCopyDst);
            for (uint32_t i = 0; i < 64; ++i)
            {
                std::vector<uint8_t> const texels(64, uint8_t(i * 3));
                commands.UploadImage(used[i], texels.data(), texels.size());
                descriptors.push_back({used[i].get()});
            }
            commands.TransitionBarrier(used, ImageLayout::kCopyDst, ImageLayout::kShaderRead);
        });
    ComputePipelinePtr pipeline = backend.Dev().CreateComputePipeline("bindless.cs");
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    BufferPtr output = backend.MakeOutput(64);
    set->BindImageArray(descriptors, 0);
    set->BindSampler(*backend.Dev().GetSampler({}), 0, 1);
    set->BindBuffer(*output, 0, 2);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.BindPipeline(pipeline);
            commands.BindDescriptorSet(set);
            commands.Dispatch(1, 1, 1);
        });
    return backend.Read(output);
}

/// The render targets and geometry of the drawing tests.
struct Scene
{
    static constexpr uint32_t kSize = 64;

    explicit Scene(Backend& backend, ImageFlags color_flags = ImageFlags::kNone)
    {
        ImageFlags const flags = ImageFlags::kRenderTarget | ImageFlags::kShaderResource;
        color = backend.Dev().CreateImage(kSize, kSize, ImageFormat::kRGBA8_UNorm, flags | color_flags);
        data = backend.Dev().CreateImage(kSize, kSize, ImageFormat::kRGBA16_Float, flags);
        // The format RenderNext renders depth with and samples it through.
        depth = backend.Dev().CreateImage(kSize, kSize, ImageFormat::kR32_Typeless,
            ImageFlags::kDepthStencil | ImageFlags::kShaderResource);
        // Two triangles with opposite winding.
        vertices = backend.MakeBuffer<Vertex>({{{-0.9f, -0.8f, 0.3f}, {1.0f, 0.2f, 0.1f, 0.5f}},
                                                  {{-0.5f, 0.8f, 0.6f}, {0.1f, 0.9f, 0.3f, 0.5f}},
                                                  {{-0.1f, -0.8f, 0.3f}, {0.2f, 0.4f, 1.0f, 0.5f}},
                                                  {{-0.9f, 0.6f, 0.5f}, {1.0f, 1.0f, 0.0f, 0.25f}},
                                                  {{-0.5f, -0.9f, 0.5f}, {0.0f, 1.0f, 1.0f, 0.75f}},
                                                  {{-0.1f, 0.6f, 0.5f}, {1.0f, 0.0f, 1.0f, 1.0f}}},
            BufferFlags::kNone);
        transform = backend.MakeBuffer<float>({0.0f, 0.0f, 1.0f, 2.0f}, BufferFlags::kConstant, 16);
        desc.vs_filename = "draw.vs";
        desc.ps_filename = "draw.ps";
        desc.color_attachment_formats = {ImageFormat::kRGBA8_UNorm, ImageFormat::kRGBA16_Float};
        desc.depth_enabled = true;
        desc.depth_attachment_format = ImageFormat::kR32_Typeless;
    }

    void Begin(CommandBuffer& commands)
    {
        commands.TransitionBarrier(std::vector<ImagePtr>{color, data, depth}, layout, ImageLayout::kRenderTarget);
        layout = ImageLayout::kRenderTarget;
        commands.ClearImage(color, 0.1f, 0.2f, 0.3f, 0.4f);
        commands.ClearImage(data, 0.0f, 0.0f, 0.0f, 0.0f);
        commands.ClearDepthImage(depth, 1.0f);
        commands.SetViewport({0.0f, 0.0f, float(kSize), float(kSize), 0.0f, 1.0f});
        commands.SetScissor({0, 0, int32_t(kSize), int32_t(kSize)});
        commands.SetRenderTargets({color, data}, depth);
        commands.SetVertexBuffer(vertices, sizeof(Vertex));
    }

    void End(CommandBuffer& commands)
    {
        commands.TransitionBarrier(std::vector<ImagePtr>{color, data, depth}, layout, ImageLayout::kShaderRead);
        layout = ImageLayout::kShaderRead;
    }

    Values Read(Backend& backend)
    {
        Values values = backend.ReadImage(*color, kSize, kSize);
        Append(values, backend.ReadImage(*data, kSize, kSize));
        Append(values, backend.ReadImage(*depth, kSize, kSize));
        return values;
    }

    ImagePtr color;
    ImagePtr data;
    ImagePtr depth;
    ImageLayout layout = ImageLayout::kUndefined;
    BufferPtr vertices;
    BufferPtr transform;
    GraphicsPipelineDesc desc;
};

Values TestDraw(Backend& backend)
{
    Values values;
    for (CullMode cull_mode : {CullMode::kNone, CullMode::kFront, CullMode::kBack})
    {
        Scene scene(backend);
        scene.desc.cull_mode = cull_mode;
        GraphicsPipelinePtr pipeline = backend.Dev().CreateGraphicsPipeline(scene.desc);
        DescriptorSetPtr set = pipeline->CreateDescriptorSet();
        set->BindBuffer(*scene.transform, 0);
        BufferPtr unrelated = backend.MakeOutput(4);
        backend.Run(
            [&](CommandBuffer& commands)
            {
                scene.Begin(commands);
                // Neither a set bound before its pipeline nor a barrier after SetRenderTargets matters.
                commands.BindDescriptorSet(set);
                commands.BindPipeline(pipeline);
                commands.StorageBarrier(unrelated);
                commands.Draw(6, 2, 0, 0);
                scene.End(commands);
            });
        Append(values, scene.Read(backend));
    }
    return values;
}

Values TestDrawIndexed(Backend& backend)
{
    Values values;
    Scene scene(backend);
    GraphicsPipelinePtr pipeline = backend.Dev().CreateGraphicsPipeline(scene.desc);
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    set->BindBuffer(*scene.transform, 0);
    BufferPtr indices16 = backend.MakeBuffer<uint16_t>({9, 9, 0, 1, 2, 0}, BufferFlags::kNone);
    BufferPtr indices32 = backend.MakeBuffer<uint32_t>({2, 1, 0}, BufferFlags::kNone);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            scene.Begin(commands);
            commands.BindPipeline(pipeline);
            commands.BindDescriptorSet(set);
            commands.SetIndexBuffer(indices16);
            // SV_InstanceID starts at zero whatever the first instance is.
            commands.DrawIndexed(3, 1, 2, 0, 5);
            commands.SetIndexBuffer(indices32);
            commands.DrawIndexed(3, 2, 0, 3, 7);
            scene.End(commands);
        });
    return scene.Read(backend);
}

Values TestBlending(Backend& backend)
{
    Values values;
    for (bool srgb : {false, true})
    {
        Scene scene(backend, ImageFlags::kSrgbViews | ImageFlags::kStorage);
        scene.desc.depth_enabled = false;
        scene.desc.color_attachment_formats[0] = srgb ? ImageFormat::kRGBA8_SRGB : ImageFormat::kRGBA8_UNorm;
        scene.desc.color_blend_attachments.resize(2);
        scene.desc.color_blend_attachments[0].blend_enabled = true;
        scene.desc.color_blend_attachments[0].src_color_blend_factor = BlendFactor::kSrcAlpha;
        scene.desc.color_blend_attachments[0].dst_color_blend_factor = BlendFactor::kOneMinusSrcAlpha;
        scene.desc.color_blend_attachments[1].color_write_mask = kColorWriteR | kColorWriteG;
        GraphicsPipelinePtr pipeline = backend.Dev().CreateGraphicsPipeline(scene.desc);
        DescriptorSetPtr set = pipeline->CreateDescriptorSet();
        set->BindBuffer(*scene.transform, 0);
        backend.Run(
            [&](CommandBuffer& commands)
            {
                scene.Begin(commands);
                // A pipeline without depth draws with the depth buffer bound.
                commands.SetRenderTargets({scene.color, scene.data}, scene.depth, srgb ? 1 : 0);
                commands.BindPipeline(pipeline);
                commands.BindDescriptorSet(set);
                commands.Draw(6, 2);
                scene.End(commands);
            });
        Append(values, scene.Read(backend));
        ImageView srgb_view;
        srgb_view.srgb = true;
        Append(values, backend.ReadImage(*scene.color, 64, 64, 0.0f, &srgb_view));
    }
    return values;
}

Values TestDescriptorSets(Backend& backend)
{
    Scene scene(backend);
    GraphicsPipelinePtr pipeline = backend.Dev().CreateGraphicsPipeline(scene.desc);
    GraphicsPipelineDesc nocull = scene.desc;
    nocull.cull_mode = CullMode::kFront;
    GraphicsPipelinePtr compatible = backend.Dev().CreateGraphicsPipeline(nocull);
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    BufferPtr right = backend.MakeBuffer<float>({1.0f, 0.2f, 0.5f, 1.0f}, BufferFlags::kConstant, 16);
    set->BindBuffer(*scene.transform, 0);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            scene.Begin(commands);
            commands.BindPipeline(pipeline);
            commands.BindDescriptorSet(set);
            commands.Draw(3);
            // The recorded draw keeps its bindings, the next one sees the new ones.
            set->BindBuffer(*right, 0);
            commands.Draw(3);
            // A set serves every pipeline with the same layout.
            commands.BindPipeline(compatible);
            commands.Draw(6);
            scene.End(commands);
        });
    Values values = scene.Read(backend);

    // Rebinding after the bound image is gone, and binding again after Clear.
    ComputePipelinePtr read = backend.Dev().CreateComputePipeline("read_cube.cs");
    DescriptorSetPtr read_set = read->CreateDescriptorSet();
    BufferPtr output = backend.MakeOutput(6);
    for (int pass = 0; pass < 3; ++pass)
    {
        ImagePtr image = backend.Dev().CreateImage(4, 4, ImageFormat::kRGBA8_UNorm,
            ImageFlags::kShaderResource | ImageFlags::kRenderTarget | ImageFlags::kCubemap, 1, 6);
        if (pass != 1)
        {
            if (pass == 2)
            {
                read_set->Clear();
            }
            read_set->BindSampler(*backend.Dev().GetSampler({}), 1);
            read_set->BindBuffer(*output, 2);
        }
        read_set->BindImage(*image, 0);
        backend.Run(
            [&](CommandBuffer& commands)
            {
                commands.TransitionBarrier(image, ImageLayout::kUndefined, ImageLayout::kRenderTarget);
                commands.ClearImage(image, 0.2f * pass, 0.0f, 0.0f, 1.0f);
                commands.TransitionBarrier(image, ImageLayout::kRenderTarget, ImageLayout::kShaderRead);
                commands.BindPipeline(read);
                commands.BindDescriptorSet(read_set);
                commands.Dispatch(1, 1, 1);
            });
        Append(values, backend.Read(output));
    }
    return values;
}

Values TestRebinding(Backend& backend)
{
    // Recorded draws keep their descriptors however often the set changes, and when it is destroyed.
    constexpr int kColumns = 9;
    Scene scene(backend);
    GraphicsPipelinePtr pipeline = backend.Dev().CreateGraphicsPipeline(scene.desc);
    std::vector<BufferPtr> transforms;
    for (int row = 0; row < 2; ++row)
    {
        for (int column = 0; column < kColumns; ++column)
        {
            // The first triangle is centered at (-0.5, -0.27).
            transforms.push_back(backend.MakeBuffer<float>(
                {-0.8f + 0.2f * column + 0.1f, (row == 0 ? 0.5f : -0.5f) + 0.05f, 0.2f, 1.0f}, BufferFlags::kConstant, 16));
        }
    }

    CommandBufferPtr commands = backend.Graphics().CreateCommandBuffer();
    scene.Begin(*commands);
    commands->BindPipeline(pipeline);
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    commands->BindDescriptorSet(set);
    for (int column = 0; column < kColumns; ++column)
    {
        set->BindBuffer(*transforms[column], 0);
        commands->Draw(3);
    }
    for (int column = 0; column < kColumns; ++column)
    {
        DescriptorSetPtr temporary = pipeline->CreateDescriptorSet();
        temporary->BindBuffer(*transforms[kColumns + column], 0);
        commands->BindDescriptorSet(temporary);
        commands->Draw(3);
    }
    commands->BindDescriptorSet(set);
    scene.End(*commands);
    backend.Graphics().Submit(std::move(commands));
    // Takes the descriptors that are free before the draws have run.
    set->BindBuffer(*transforms[0], 0);
    backend.Graphics().WaitIdle();

    Values values = backend.ReadImage(*scene.data, Scene::kSize, Scene::kSize);
    for (int row = 0; row < 2; ++row)
    {
        for (int column = 0; column < kColumns; ++column)
        {
            uint32_t const x = uint32_t((0.2f + 0.2f * column) * 0.5f * Scene::kSize);
            uint32_t const y = row == 0 ? Scene::kSize / 4 : Scene::kSize * 3 / 4;
            Require(values[(y * Scene::kSize + x) * 4] > 0.0f,
                "the draw in row " + std::to_string(row) + ", column " + std::to_string(column) + " lost its descriptors");
        }
    }
    return values;
}

Values TestDepthPrepass(Backend& backend)
{
    // A depth-only pass, then a pass that samples the depth it wrote and one that draws where it is equal.
    Scene scene(backend);
    GraphicsPipelineDesc prepass = scene.desc;
    prepass.ps_filename = "depth.ps";
    prepass.color_attachment_formats.clear();
    GraphicsPipelineDesc main_pass = scene.desc;
    main_pass.depth_func = DepthFunc::kLessEqual;
    main_pass.depth_write_enabled = false;
    GraphicsPipelineDesc copy;
    copy.vs_filename = "fullscreen.vs";
    copy.ps_filename = "texture.ps";
    copy.color_attachment_formats = {ImageFormat::kRGBA16_Float};
    GraphicsPipelinePtr prepass_pipeline = backend.Dev().CreateGraphicsPipeline(prepass);
    GraphicsPipelinePtr main_pipeline = backend.Dev().CreateGraphicsPipeline(main_pass);
    GraphicsPipelinePtr copy_pipeline = backend.Dev().CreateGraphicsPipeline(copy);
    DescriptorSetPtr prepass_set = prepass_pipeline->CreateDescriptorSet();
    DescriptorSetPtr main_set = main_pipeline->CreateDescriptorSet();
    DescriptorSetPtr copy_set = copy_pipeline->CreateDescriptorSet();
    prepass_set->BindBuffer(*scene.transform, 0);
    main_set->BindBuffer(*scene.transform, 0);
    copy_set->BindImage(*scene.depth, 0);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            scene.Begin(commands);
            commands.SetRenderTargets({}, scene.depth);
            commands.BindPipeline(prepass_pipeline);
            commands.BindDescriptorSet(prepass_set);
            commands.Draw(6);
            commands.SetRenderTargets({scene.color, scene.data}, scene.depth);
            commands.BindPipeline(main_pipeline);
            commands.BindDescriptorSet(main_set);
            commands.Draw(6);
            scene.End(commands);
        });
    Values values = scene.Read(backend);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier(scene.data, ImageLayout::kShaderRead, ImageLayout::kRenderTarget);
            commands.SetViewport({0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f});
            commands.SetScissor({8, 4, 40, 32});
            commands.SetRenderTarget(scene.data, nullptr);
            commands.BindPipeline(copy_pipeline);
            commands.BindDescriptorSet(copy_set);
            commands.Draw(3);
            commands.TransitionBarrier(scene.data, ImageLayout::kRenderTarget, ImageLayout::kShaderRead);
        });
    Append(values, backend.ReadImage(*scene.data, 64, 64));
    return values;
}

Values TestCopies(Backend& backend)
{
    // Each copy depends on the one before, across command buffers that are submitted without waiting,
    // and the sources are released before their copies run.
    BufferFlags const flags = BufferFlags::kShaderResource | BufferFlags::kStorage;
    std::vector<float> data(4096);
    for (size_t i = 0; i < data.size(); ++i)
    {
        data[i] = float(i);
    }
    BufferPtr current = backend.MakeBuffer(data, flags);
    for (int i = 0; i < 40; ++i)
    {
        CommandBufferPtr commands = backend.Graphics().CreateCommandBuffer();
        for (int k = 0; k < 4; ++k)
        {
            BufferPtr next = backend.Dev().CreateBuffer(data.size() * 4, 4, flags);
            commands->CopyBuffer(current, 0, next, 4, data.size() * 4 - 4);
            commands->CopyBuffer(current, data.size() * 4 - 4, next, 0, 4);
            current = next;
        }
        backend.Graphics().Submit(std::move(commands));
    }
    Values values = backend.Read(current);
    Require(values[160] == 0.0f && values[161] == 1.0f, "copies ran out of order");
    Require(current->GetGpuAddress() != 0, "a buffer has no GPU address");

    // Rows of a buffer that is copied to an image start at multiples of 256 bytes.
    std::vector<uint8_t> const rows = Noise(256 * 8, 3);
    BufferPtr upload = backend.Dev().CreateBuffer(rows.size(), 1, BufferFlags::kCpuAccess);
    std::memcpy(upload->Map(), rows.data(), rows.size());
    upload->Unmap();
    ImagePtr first = backend.Dev().CreateImage(12, 8, ImageFormat::kRGBA8_UNorm, ImageFlags::kShaderResource);
    ImagePtr second = backend.Dev().CreateImage(12, 8, ImageFormat::kRGBA8_UNorm, ImageFlags::kShaderResource);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.TransitionBarrier({first, second}, ImageLayout::kUndefined, ImageLayout::kCopyDst);
            commands.CopyBufferToImage(first, upload);
            commands.TransitionBarrier(first, ImageLayout::kCopyDst, ImageLayout::kCopySrc);
            commands.CopyImage(second, first);
            commands.TransitionBarrier(second, ImageLayout::kCopyDst, ImageLayout::kShaderRead);
        });
    Append(values, backend.ReadImage(*second, 12, 8));
    return values;
}

Values TestRelease(Backend& backend)
{
    // The queue lets go of finished command buffers, and of what they keep alive, without WaitIdle.
    BufferPtr source = backend.Dev().CreateBuffer(1024, 4, BufferFlags::kCpuAccess);
    BufferPtr target = backend.Dev().CreateBuffer(1024, 4, BufferFlags::kStorage);
    std::weak_ptr<Buffer> const released = source;
    CommandBufferPtr commands = backend.Graphics().CreateCommandBuffer();
    commands->CopyBuffer(source, 0, target, 0, 1024);
    source.reset();
    backend.Graphics().Submit(std::move(commands));
    double const start = Seconds();
    while (!released.expired() && Seconds() - start < 2.0)
    {
        backend.Graphics().Submit(backend.Graphics().CreateCommandBuffer());
    }
    Require(released.expired(), "finished command buffers are kept");
    backend.Graphics().WaitIdle();
    return {};
}

Values TestRays(Backend& backend)
{
    if (!backend.Dev().SupportsRayQuery())
    {
        std::printf("    ray queries are not supported\n");
        return {};
    }
    BufferFlags const input = BufferFlags::kAccelerationStructureBuildInput | BufferFlags::kShaderResource;
    AccelerationStructureGeometryDesc geometry;
    geometry.vertex_buffer = backend.MakeBuffer<float>({0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1}, input, 12);
    geometry.vertex_stride = 12;
    geometry.vertex_count = 6;
    geometry.index_buffer = backend.MakeBuffer<uint32_t>({0, 1, 2, 3, 4, 5}, input);
    geometry.index_count = 6;
    AccelerationStructurePtr bottom = backend.Dev().CreateBottomLevelAccelerationStructure({geometry});
    AccelerationStructurePtr top = backend.Dev().CreateTopLevelAccelerationStructure(2);
    std::vector<AccelerationStructureInstanceDesc> instances(2);
    instances[0].bottom_level = instances[1].bottom_level = bottom.get();
    instances[0].instance_id = 5;
    instances[1].instance_id = 6;
    instances[1].instance_mask = 0x2;
    instances[1].transform[0][3] = 10.0f;
    instances[1].transform[2][2] = -1.0f;  // Mirrored: the winding flips.
    ComputePipelinePtr pipeline = backend.Dev().CreateComputePipeline("rays.cs");
    DescriptorSetPtr set = pipeline->CreateDescriptorSet();
    BufferPtr output = backend.MakeOutput(16);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.BuildBottomLevelAccelerationStructure(*bottom, {geometry});
            commands.BuildTopLevelAccelerationStructure(*top, instances);
        });
    set->BindAccelerationStructure(*top, 0);
    set->BindBuffer(*output, 1);
    backend.Run(
        [&](CommandBuffer& commands)
        {
            commands.BindPipeline(pipeline);
            commands.BindDescriptorSet(set);
            commands.Dispatch(1, 1, 1);
        });
    return backend.Read(output);
}

Values TestShaderCache(Backend& backend)
{
    fs::path const root = fs::temp_directory_path()
        / ("gpuapi_tests_" + std::to_string(GetCurrentProcessId()) + (backend.Type() == ApiType::kVulkan ? "_vk" : "_dx"));
    fs::path const shaders = root / "shaders";
    fs::path const cache = root / "cache";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(shaders);
    for (fs::directory_entry const& entry : fs::directory_iterator(GPU_API_TEST_SHADERS))
    {
        fs::copy_file(entry.path(), shaders / entry.path().filename());
    }
    auto write = [&](char const* name, std::string const& text) { std::ofstream(shaders / name) << text; };
    write("value.hlsli", "#define VALUE 1.0f\n");
    write("value.cs", "#include \"value.hlsli\"\nRWStructuredBuffer<float4> o : register(u0);\n"
                      "[numthreads(1, 1, 1)] void main() { o[0] = VALUE; }\n");

    auto file_count = [&] { return size_t(std::distance(fs::directory_iterator(cache), fs::directory_iterator())); };
    size_t const shader_count = size_t(std::distance(fs::directory_iterator(shaders), fs::directory_iterator())) - 1;
    double times[2] = {};
    for (double& time : times)
    {
        std::unique_ptr<Api> api(Api::Create(backend.Type()));
        api->SetShaderPath(shaders.string().c_str());
        api->SetShaderCachePath(cache.string().c_str());
        double const start = Seconds();
        api->PrecompileShaders();
        time = Seconds() - start;
        Require(fs::exists(cache) && file_count() == shader_count, "the cache does not hold every shader");
    }
    std::printf("    precompiled in %.2f s, from the cache in %.3f s\n", times[0], times[1]);

    std::unique_ptr<Api> api(Api::Create(backend.Type()));
    api->SetShaderPath(shaders.string().c_str());
    api->SetShaderCachePath(cache.string().c_str());
    DevicePtr device = api->CreateDevice();
    auto run = [&]
    {
        // The pipelines of another device: only their creation is of interest.
        return device->CreateComputePipeline("value.cs");
    };
    ComputePipelinePtr pipeline = run();
    for (fs::directory_entry const& entry : fs::directory_iterator(cache))
    {
        fs::resize_file(entry.path(), fs::file_size(entry.path()) / 2);  // Damaged files are ignored.
    }
    run();
    write("value.hlsli", "#define VALUE nonsense\n");
    PipelineReloadResult result = device->ReloadPipelines();
    Require(!result.success && result.error.find("value.cs") != std::string::npos
            && result.error.find("nonsense") != std::string::npos, "a shader error was not reported");
    write("value.hlsli", "#define VALUE 3.0f\n");
    Require(device->ReloadPipelines().success, "the repaired shader did not reload");
    pipeline.reset();
    device.reset();
    fs::remove_all(root, error);
    return {};
}

void PumpMessages()
{
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
    {
        DispatchMessageW(&message);
    }
}

Values TestWindow(Backend& backend)
{
    WNDCLASSW window_class = {};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"GpuApiTests";
    RegisterClassW(&window_class);
    HWND const window = CreateWindowW(window_class.lpszClassName, L"GpuApiTests", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100,
        100, 640, 480, nullptr, nullptr, window_class.hInstance, nullptr);
    Require(window != nullptr, "no window");
    {
        SwapchainPtr swapchain = backend.Dev().CreateSwapchain(window, 640, 480, 3);
        for (int frame = 0; frame < 120; ++frame)
        {
            PumpMessages();
            if (frame == 30)
                SetWindowPos(window, nullptr, 0, 0, 900, 500, SWP_NOMOVE | SWP_NOZORDER);
            if (frame == 60)
                ShowWindow(window, SW_MINIMIZE);
            if (frame == 90)
                ShowWindow(window, SW_RESTORE);
            CommandBufferPtr commands = backend.Graphics().CreateCommandBuffer();
            ImagePtr image = swapchain->GetCurrentImage();
            commands->TransitionBarrier(image, ImageLayout::kPresent, ImageLayout::kRenderTarget);
            commands->ClearImage(image, frame / 120.0f, 0.2f, 0.4f, 1.0f);
            commands->TransitionBarrier(image, ImageLayout::kRenderTarget, ImageLayout::kPresent);
            backend.Graphics().Submit(std::move(commands));
            swapchain->Present();
        }
        backend.Dev().WaitIdle();
    }
    DestroyWindow(window);
    return {};
}

struct Test
{
    char const* name;
    Values (*run)(Backend& backend);
};

constexpr Test kTests[] = {
    {"layout", TestLayout},
    {"texture_formats", TestTextureFormats},
    {"large_upload", TestLargeUpload},
    {"cubemap", TestCubemap},
    {"samplers", TestSamplers},
    {"bindless", TestBindless},
    {"draw", TestDraw},
    {"draw_indexed", TestDrawIndexed},
    {"blending", TestBlending},
    {"descriptor_sets", TestDescriptorSets},
    {"rebinding", TestRebinding},
    {"depth_prepass", TestDepthPrepass},
    {"copies", TestCopies},
    {"release", TestRelease},
    {"rays", TestRays},
    {"shader_cache", TestShaderCache},
    {"window", TestWindow},
};

/// Describes the first difference, or returns an empty string.
std::string Compare(Values const& lhs, Values const& rhs)
{
    if (lhs.size() != rhs.size())
    {
        return "different result sizes";
    }
    size_t count = 0;
    size_t first = 0;
    for (size_t i = 0; i < lhs.size(); ++i)
    {
        if (!(std::fabs(lhs[i] - rhs[i]) <= 0.006f * (std::max)(1.0f, std::fabs(lhs[i]))) && count++ == 0)
        {
            first = i;
        }
    }
    return count == 0 ? std::string()
                      : std::to_string(count) + " of " + std::to_string(lhs.size()) + " values differ, first at "
            + std::to_string(first) + ": D3D12 " + std::to_string(lhs[first]) + ", Vulkan " + std::to_string(rhs[first]);
}
}  // namespace

int main(int argc, char** argv)
{
    // Failed assertions end the run instead of opening a dialog.
    _set_error_mode(_OUT_TO_STDERR);

    std::vector<ApiType> types = {ApiType::kD3D12};
#if GPU_API_HAS_VULKAN
    types.push_back(ApiType::kVulkan);
#endif
    std::vector<std::string> filters;
    bool window = false;
    for (int i = 1; i < argc; ++i)
    {
        std::string const argument = argv[i];
        if (argument == "--d3d12")
            types = {ApiType::kD3D12};
        else if (argument == "--vulkan")
            types = {ApiType::kVulkan};
        else if (argument == "--window")
            window = true;
        else
            filters.push_back(argument);
    }

    int failures = 0;
    std::map<std::string, Values> reference;
    for (ApiType type : types)
    {
        char const* const type_name = type == ApiType::kD3D12 ? "D3D12" : "Vulkan";
        for (Test const& test : kTests)
        {
            bool const selected = filters.empty() ? window || test.run != TestWindow
                                                  : std::any_of(filters.begin(), filters.end(), [&](std::string const& filter)
                                                      { return std::string(test.name).find(filter) != std::string::npos; });
            if (!selected)
            {
                continue;
            }

            std::string error;
            try
            {
                Backend backend(type);
                Values values = test.run(backend);
                if (type == ApiType::kD3D12)
                {
                    reference[test.name] = std::move(values);
                }
                else if (types.size() > 1 && reference.count(test.name))
                {
                    error = Compare(reference[test.name], values);
                }
            }
            catch (std::exception const& exception)
            {
                error = exception.what();
            }
            std::printf("%s  %-6s %s%s%s\n", error.empty() ? "ok  " : "FAIL", type_name, test.name,
                error.empty() ? "" : ": ", error.c_str());
            std::fflush(stdout);
            failures += error.empty() ? 0 : 1;
        }
    }
    std::printf("%d failure(s)\n", failures);
    return failures;
}
