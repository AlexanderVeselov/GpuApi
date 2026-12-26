add_executable(GpuApiTests
    backend_tests.cpp
    shaders/bindless.cs
    shaders/depth.ps
    shaders/draw.ps
    shaders/draw.vs
    shaders/fullscreen.vs
    shaders/layout.cs
    shaders/rays.cs
    shaders/read_cube.cs
    shaders/read_texture.cs
    shaders/texture.ps
    shaders/write_array.cs
)
target_link_libraries(GpuApiTests PRIVATE GpuApi d3d12.lib user32.lib)
# Only the readback uses the D3D12 backend directly.
target_include_directories(GpuApiTests PRIVATE ../src)
target_compile_definitions(GpuApiTests PRIVATE
    GPU_API_TEST_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
    $<$<BOOL:${GPU_API_BUILD_VULKAN}>:GPU_API_HAS_VULKAN=1>
)

add_custom_command(TARGET GpuApiTests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${GPU_API_DXC_BIN_DIR}/dxcompiler.dll" "${GPU_API_DXC_BIN_DIR}/dxil.dll"
            "$<TARGET_FILE_DIR:GpuApiTests>")
