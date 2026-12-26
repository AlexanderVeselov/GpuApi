# GpuApi

GpuApi is a compact C++17 rendering abstraction over Direct3D 12 and Vulkan.
It exposes the pieces needed by the renderer without trying to hide the
explicit GPU programming model: devices, queues, command buffers, buffers,
images, swapchains, pipelines, descriptor sets, samplers and acceleration
structures.

The library is currently Windows-focused. Shaders are written in HLSL and
compiled with DXC for both backends. Vulkan shaders are compiled to SPIR-V and
reflected with SPIRV-Reflect.

## Features

- Direct3D 12 and Vulkan backend selection through `gpu::Api::Create`
- Graphics pipelines with reflected vertex inputs, render target formats and optional depth state
- Compute pipelines with reflected resource bindings
- Descriptor sets for buffers, images, image arrays, samplers and acceleration structures
- Buffer creation with CPU access, shader-resource, storage and acceleration-structure usage flags
- Images with render target, depth/stencil, shader resource, storage, mip and array support, and BC1-BC3 textures
- Swapchain creation from a Win32 window handle
- Command buffers for draw, dispatch, copies, clears, barriers, render target binding, viewport and scissor
- Runtime pipeline hot reload through `Device::ReloadPipelines`
- Shader cache in memory and on disk, and parallel compilation (`Api::SetShaderCachePath`, `Api::PrecompileShaders`)
- Hardware ray tracing support through Ray Query acceleration structures
- [Dear ImGui](https://github.com/ocornut/imgui) integration for both backends

## Repository Layout

```text
inc/                     Public backend-independent API
src/common/              Shared shader compilation and cache, upload pages, pipeline reload and reflection types
src/d3d12/               Direct3D 12 backend
src/vulkan/              Vulkan backend
samples/hello_triangle/  Graphics pipeline sample
samples/rotating_cube/   Indexed graphics and depth-buffer sample
samples/shadertoy/       Compute pipeline sample
tests/                   Runs the same code on both backends and compares the results
third_party/             Bundled DXC, GLFW binaries and SPIRV-Reflect
```

## Requirements

- Windows
- CMake 3.22 or newer
- A C++17-capable MSVC toolchain
- GLFW discoverable by `find_package(glfw3)`

If you keep the default `GPU_API_BUILD_VULKAN=ON`, Vulkan SDK must be available
to CMake through `find_package(Vulkan)`.

DXC and SPIRV-Reflect are included under `third_party/`.

## Build

```powershell
cmake -S . -B build
cmake --build build --config Debug
```

To build only the D3D12 backend:

```powershell
cmake -S . -B build -DGPU_API_BUILD_VULKAN=OFF
cmake --build build --config Debug
```

The sample targets are built with the library:

- `HelloTriangle`
- `RotatingCube`
- `Shadertoy`

The sample CMake files copy `dxcompiler.dll` and `dxil.dll` next to the built
executables.

## Basic Usage

```cpp
#include "gpu_api.hpp"
#include "gpu_device.hpp"
#include "gpu_pipeline.hpp"
#include "gpu_queue.hpp"
#include "gpu_swapchain.hpp"

auto api = gpu::Api::Create(gpu::ApiType::kVulkan);
gpu::DevicePtr device = api->CreateDevice();

gpu::SwapchainPtr swapchain = device->CreateSwapchain(hwnd,
    width, height, 3);

gpu::GraphicsPipelineDesc desc;
desc.vs_filename = "shader.vs";
desc.ps_filename = "shader.ps";
desc.color_attachment_formats = { swapchain->GetFormat() };

gpu::GraphicsPipelinePtr pipeline = device->CreateGraphicsPipeline(desc);
gpu::Queue& queue = device->GetQueue(gpu::QueueType::kGraphics);

gpu::CommandBufferPtr cmd = queue.CreateCommandBuffer();
gpu::ImagePtr backbuffer = swapchain->GetCurrentImage();

cmd->TransitionBarrier(backbuffer, gpu::ImageLayout::kPresent, gpu::ImageLayout::kRenderTarget);
cmd->ClearImage(backbuffer, 0.1f, 0.1f, 0.1f, 1.0f);
cmd->BindPipeline(pipeline);
cmd->SetRenderTarget(backbuffer, nullptr);
cmd->Draw(3);
cmd->TransitionBarrier(backbuffer, gpu::ImageLayout::kRenderTarget, gpu::ImageLayout::kPresent);

queue.Submit(std::move(cmd));
swapchain->Present();
```

Switching backends is a one-line change:

```cpp
auto api = gpu::Api::Create(gpu::ApiType::kD3D12);
// or
auto api = gpu::Api::Create(gpu::ApiType::kVulkan);
```

## Shaders for Both Backends

The backends behave alike, with buffer packing, clip space, `SV_InstanceID` and `SV_Position.w` as in
Direct3D. HLSL needs a few conventions to compile for both:

- Declare root constants as `ROOT_CONSTANTS ConstantBuffer<T> g_RootConstants : register(...)`. The macro
  makes them push constants in Vulkan.
- Declare storage images as `IMAGE_FORMAT("rgba8") RWTexture2D<float4> ...`, with the format of the image.
  Vulkan needs it; without the macro DXC derives a format from the element type.
- Give every resource of a register space its own number, whatever its register type: `t0` and `b0` in one
  space are the same Vulkan binding.
- `SV_VertexID` includes the first vertex or vertex offset of the draw in Vulkan, but not in Direct3D 12.

The Vulkan backend needs a Vulkan 1.3 device. Its backbuffers take the size of the window when it is
resized; the Direct3D 12 ones keep their size and are stretched.

## Tests

```powershell
cmake -S . -B build -DGPU_API_BUILD_TESTS=ON
cmake --build build --config Release --target GpuApiTests
build\tests\Release\GpuApiTests.exe --window
```

## Samples

`samples/hello_triangle` creates a swapchain, graphics pipeline, vertex buffer,
descriptor set and renders a triangle.

`samples/rotating_cube` renders an indexed, depth-tested cube with a per-frame
MVP constant buffer.

`samples/shadertoy` creates a storage image, dispatches a compute shader into
it, then copies the result into the swapchain image.

## Current Limitations

- The platform layer is Win32-only.
- Shaders are loaded by filename from the configured shader path.
- Hardware ray tracing is limited to Ray Query from compute shaders.
- Ray tracing pipelines, shader binding tables and `DispatchRays` are not part of the API.
- Descriptor image binding currently uses the default image view unless a specific `ImageView` is provided.
- Synchronization is intentionally explicit; callers are responsible for image layout transitions and pass ordering.
- The API is still evolving and favors clarity over broad feature coverage.
