#include "vulkan_command_buffer.hpp"

#include "vulkan_acceleration_structure.hpp"
#include "vulkan_buffer.hpp"
#include "vulkan_descriptor_set.hpp"
#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"
#include "vulkan_image.hpp"
#include "vulkan_pipeline.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace gpu
{
namespace
{
uint32_t MipExtent(uint32_t base_extent, uint32_t mip_level)
{
    return (std::max)(1u, base_extent >> mip_level);
}
}

/// Vulkan also clears images outside of a render pass, but only in these layouts.
static void CheckTransferClearLayout(VulkanImage const& image)
{
    THROW_IF(image.GetLayout() != ImageLayout::kCopyDst && image.GetLayout() != ImageLayout::kShaderReadWrite,
        "A clear needs the image in the render target layout");
}

static VkImageAspectFlags GetImageAspect(Image const& image)
{
    return IsDepthImage(image) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

static VkAccelerationStructureGeometryKHR ToVkGeometryDesc(AccelerationStructureGeometryDesc const& geometry)
{
    if (!geometry.vertex_buffer || !geometry.index_buffer)
    {
        throw std::runtime_error(
            "VulkanCommandBuffer::BuildBottomLevelAccelerationStructure: geometry buffers must not be null");
    }

    VkAccelerationStructureGeometryKHR desc{};
    desc.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    desc.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    desc.flags = geometry.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    desc.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    desc.geometry.triangles.vertexFormat = ToVkFormat(geometry.vertex_format);
    desc.geometry.triangles.vertexData.deviceAddress = geometry.vertex_buffer->GetGpuAddress() + geometry.vertex_offset;
    desc.geometry.triangles.vertexStride = geometry.vertex_stride;
    desc.geometry.triangles.maxVertex = geometry.vertex_count - 1;
    desc.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
    desc.geometry.triangles.indexData.deviceAddress = geometry.index_buffer->GetGpuAddress() + geometry.index_offset;
    return desc;
}

static VkAccelerationStructureGeometryKHR CreateTopLevelGeometryDesc(Buffer& instance_buffer)
{
    VkAccelerationStructureGeometryKHR desc{};
    desc.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    desc.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    desc.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    desc.geometry.instances.arrayOfPointers = VK_FALSE;
    desc.geometry.instances.data.deviceAddress = instance_buffer.GetGpuAddress();
    return desc;
}

static VkAccelerationStructureInstanceKHR ToVkInstanceDesc(AccelerationStructureInstanceDesc const& instance)
{
    auto* bottom_level = dynamic_cast<VulkanAccelerationStructure*>(instance.bottom_level);
    if (!bottom_level || bottom_level->GetType() != AccelerationStructureType::kBottomLevel)
    {
        throw std::runtime_error("VulkanCommandBuffer::BuildTopLevelAccelerationStructure: instance BLAS is invalid");
    }

    VkAccelerationStructureInstanceKHR desc{};
    std::memcpy(desc.transform.matrix, instance.transform, sizeof(desc.transform.matrix));
    desc.instanceCustomIndex = instance.instance_id;
    desc.mask = instance.instance_mask;
    desc.instanceShaderBindingTableRecordOffset = 0;
    desc.flags = 0;
    desc.accelerationStructureReference = bottom_level->GetDeviceAddress();
    return desc;
}

VulkanCommandBuffer::VulkanCommandBuffer(VulkanDevice& device, VkCommandPool command_pool)
    : device_(device), command_pool_(command_pool)
{
    VkCommandBufferAllocateInfo allocate_info{};
    allocate_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate_info.commandPool = command_pool_;
    allocate_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate_info.commandBufferCount = 1;

    VkResult status = vkAllocateCommandBuffers(device_.GetDevice(), &allocate_info, &command_buffer_);
    VK_THROW_IF_FAILED(status, "Failed to allocate Vulkan command buffer");

    Begin();
}

VulkanCommandBuffer::~VulkanCommandBuffer()
{
    if (command_buffer_ != VK_NULL_HANDLE)
    {
        vkFreeCommandBuffers(device_.GetDevice(), command_pool_, 1, &command_buffer_);
    }
}

void VulkanCommandBuffer::Begin()
{
    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    VkResult status = vkBeginCommandBuffer(command_buffer_, &begin_info);
    VK_THROW_IF_FAILED(status, "Failed to begin Vulkan command buffer");

    // Command lists submitted to a Direct3D 12 queue see the results of the ones before them.
    FullBarrier();
}

void VulkanCommandBuffer::FullBarrier()
{
    EndRendering();

    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
        &barrier, 0, nullptr, 0, nullptr);
}

void VulkanCommandBuffer::Close()
{
    if (closed_)
    {
        return;
    }

    EndRendering();

    VkResult status = vkEndCommandBuffer(command_buffer_);
    VK_THROW_IF_FAILED(status, "Failed to end Vulkan command buffer");

    closed_ = true;
}

void VulkanCommandBuffer::EndRendering()
{
    if (!rendering_active_)
    {
        return;
    }

    vkCmdEndRendering(command_buffer_);
    rendering_active_ = false;
}

void VulkanCommandBuffer::SetVertexBuffer(BufferPtr buffer, std::size_t vertex_stride)
{
    auto* vulkan_buffer = dynamic_cast<VulkanBuffer*>(buffer.get());
    THROW_IF(!vulkan_buffer, "Vertex buffer does not belong to the Vulkan backend");
    current_vertex_stride_ = static_cast<uint32_t>(vertex_stride);
    THROW_IF(current_graphics_pipeline_ && current_graphics_pipeline_->GetVertexStride() != 0
            && current_graphics_pipeline_->GetVertexStride() != current_vertex_stride_,
        "Vertex buffer stride does not match the current Vulkan graphics pipeline input layout");

    VkBuffer vertex_buffers[] = {vulkan_buffer->GetBuffer()};
    VkDeviceSize offsets[] = {0};
    vkCmdBindVertexBuffers(command_buffer_, 0, 1, vertex_buffers, offsets);
}

void VulkanCommandBuffer::SetIndexBuffer(BufferPtr buffer)
{
    auto* vulkan_buffer = dynamic_cast<VulkanBuffer*>(buffer.get());
    THROW_IF(!vulkan_buffer, "Index buffer does not belong to the Vulkan backend");

    vkCmdBindIndexBuffer(command_buffer_, vulkan_buffer->GetBuffer(), 0,
        vulkan_buffer->GetStride() == sizeof(uint16_t) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}

void VulkanCommandBuffer::Dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z)
{
    THROW_IF(!current_compute_pipeline_, "Dispatch requires a compute pipeline");
    EndRendering();
    BindDescriptors(*current_compute_pipeline_, VK_PIPELINE_BIND_POINT_COMPUTE);

    vkCmdDispatch(command_buffer_, x, y, z);
}

void VulkanCommandBuffer::Draw(uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex,
    uint32_t first_instance)
{
    PrepareDraw();

    vkCmdDraw(command_buffer_, vertex_count, instance_count, first_vertex, first_instance);
}

void VulkanCommandBuffer::DrawIndexed(uint32_t index_count, uint32_t instance_count, uint32_t first_index,
    int32_t vertex_offset, uint32_t first_instance)
{
    PrepareDraw();

    vkCmdDrawIndexed(command_buffer_, index_count, instance_count, first_index, vertex_offset, first_instance);
}

void VulkanCommandBuffer::BindPipeline(GraphicsPipelinePtr const& pipeline)
{
    auto* vulkan_pipeline = dynamic_cast<VulkanGraphicsPipeline*>(pipeline.get());
    THROW_IF(!vulkan_pipeline, "Graphics pipeline does not belong to the Vulkan backend");
    THROW_IF(current_vertex_stride_ != 0 && vulkan_pipeline->GetVertexStride() != 0
            && vulkan_pipeline->GetVertexStride() != current_vertex_stride_,
        "Current vertex buffer stride does not match the Vulkan graphics pipeline input layout");

    current_graphics_pipeline_ = vulkan_pipeline;
    current_compute_pipeline_ = nullptr;
    current_pipeline_bind_point_ = VK_PIPELINE_BIND_POINT_GRAPHICS;
    vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_pipeline->GetPipeline());
}

void VulkanCommandBuffer::BindPipeline(ComputePipelinePtr const& pipeline)
{
    auto* vulkan_pipeline = dynamic_cast<VulkanComputePipeline*>(pipeline.get());
    THROW_IF(!vulkan_pipeline, "Compute pipeline does not belong to the Vulkan backend");

    current_compute_pipeline_ = vulkan_pipeline;
    current_graphics_pipeline_ = nullptr;
    current_pipeline_bind_point_ = VK_PIPELINE_BIND_POINT_COMPUTE;
    vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_pipeline->GetPipeline());
}

void VulkanCommandBuffer::BindDescriptorSet(DescriptorSetPtr const& descriptor_set)
{
    auto* vulkan_descriptor_set = dynamic_cast<VulkanDescriptorSet*>(descriptor_set.get());
    THROW_IF(!vulkan_descriptor_set, "Descriptor set does not belong to the Vulkan backend");

    // The next draw or dispatch binds it, with the resources it holds by then.
    current_descriptor_set_ = vulkan_descriptor_set;
}

void VulkanCommandBuffer::BindDescriptors(VulkanPipeline const& pipeline, VkPipelineBindPoint bind_point)
{
    if (!current_descriptor_set_)
    {
        return;
    }

    THROW_IF(&current_descriptor_set_->GetLayout() != &pipeline.GetLayout()
            && !current_descriptor_set_->GetLayout().IsCompatibleWith(pipeline.GetLayout()),
        "Descriptor set layout does not match the current Vulkan pipeline layout");

    VulkanDescriptorSetInstancePtr instance = current_descriptor_set_->GetInstance();
    if (instance->GetDescriptorSets().empty()
        || (instance == bound_descriptors_ && pipeline.GetPipelineLayout() == bound_layout_))
    {
        return;
    }

    vkCmdBindDescriptorSets(command_buffer_, bind_point, pipeline.GetPipelineLayout(), 0,
        static_cast<uint32_t>(instance->GetDescriptorSets().size()), instance->GetDescriptorSets().data(), 0, nullptr);
    bound_descriptors_ = instance;
    bound_layout_ = pipeline.GetPipelineLayout();
    descriptor_instances_.push_back(std::move(instance));
}

void VulkanCommandBuffer::SetRootConstants(void const* data, size_t data_size, size_t dst_offset)
{
    THROW_IF(!data || data_size == 0, "Root-constant data is empty");
    THROW_IF((data_size % sizeof(uint32_t)) != 0 || (dst_offset % sizeof(uint32_t)) != 0,
        "Root-constant data size and offset must be 32-bit aligned");
    THROW_IF(current_pipeline_bind_point_ == VK_PIPELINE_BIND_POINT_MAX_ENUM,
        "A Vulkan pipeline must be bound before setting root constants");

    VulkanPipelineLayout const* layout = nullptr;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    if (current_pipeline_bind_point_ == VK_PIPELINE_BIND_POINT_GRAPHICS)
    {
        THROW_IF(!current_graphics_pipeline_, "No Vulkan graphics pipeline is currently bound");
        layout = &current_graphics_pipeline_->GetLayout();
        pipeline_layout = current_graphics_pipeline_->GetPipelineLayout();
    }
    else
    {
        THROW_IF(!current_compute_pipeline_, "No Vulkan compute pipeline is currently bound");
        layout = &current_compute_pipeline_->GetLayout();
        pipeline_layout = current_compute_pipeline_->GetPipelineLayout();
    }

    VulkanBinding const& root_constant = layout->FindRootConstants();

    constexpr uint32_t kMaxUInt32 = (std::numeric_limits<uint32_t>::max)();
    THROW_IF(data_size > kMaxUInt32, "Root-constant data size exceeds Vulkan uint32_t range");
    THROW_IF(dst_offset > kMaxUInt32, "Root-constant destination offset exceeds Vulkan uint32_t range");
    THROW_IF(dst_offset > kMaxUInt32 - root_constant.push_constant_offset,
        "Root-constant destination offset overflows push-constant range");

    uint32_t const write_size = static_cast<uint32_t>(data_size);
    uint32_t const write_offset = root_constant.push_constant_offset + static_cast<uint32_t>(dst_offset);
    THROW_IF(write_size > kMaxUInt32 - write_offset, "Root-constant write range overflows Vulkan uint32_t range");
    THROW_IF(write_offset + write_size > root_constant.push_constant_offset + root_constant.push_constant_size,
        "Root-constant write range exceeds push-constant size");

    vkCmdPushConstants(command_buffer_, pipeline_layout, root_constant.stage_flags, write_offset, write_size, data);
}

void VulkanCommandBuffer::SetRenderTarget(ImagePtr color_attachment, ImagePtr depth_attachment)
{
    std::vector<ImagePtr> color_attachments;
    if (color_attachment)
    {
        color_attachments.push_back(color_attachment);
    }

    SetRenderTargets(color_attachments, depth_attachment);
}

void VulkanCommandBuffer::SetRenderTargets(std::vector<ImagePtr> const& color_attachments, ImagePtr depth_attachment,
    uint32_t srgb_color_mask)
{
    EndRendering();

    THROW_IF(color_attachments.empty() && !depth_attachment, "SetRenderTargets requires at least one attachment");
    for (ImagePtr const& attachment : color_attachments)
    {
        THROW_IF(!dynamic_cast<VulkanImage*>(attachment.get()), "Color attachment does not belong to the Vulkan backend");
        THROW_IF(IsDepthImage(*attachment), "Color attachment must not be a depth image");
    }
    if (depth_attachment)
    {
        THROW_IF(!dynamic_cast<VulkanImage*>(depth_attachment.get()),
            "Depth attachment does not belong to the Vulkan backend");
        THROW_IF(!IsDepthImage(*depth_attachment), "Depth attachment must be a depth image");
    }

    // Rendering begins with the next draw: barriers and copies may come first.
    color_attachments_ = color_attachments;
    depth_attachment_ = std::move(depth_attachment);
    srgb_color_mask_ = srgb_color_mask;
}

void VulkanCommandBuffer::BeginRendering(bool with_depth, VkClearValue const* clear_value)
{
    EndRendering();

    VkExtent2D extent = {UINT32_MAX, UINT32_MAX};
    uint32_t layer_count = UINT32_MAX;
    auto make_attachment = [&](Image& image, ImageView const& view, VkImageLayout layout)
    {
        extent.width = (std::min)(extent.width, image.GetWidth());
        extent.height = (std::min)(extent.height, image.GetHeight());
        layer_count = (std::min)(layer_count, image.GetArraySize());

        VkRenderingAttachmentInfo attachment = {};
        attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        attachment.imageView = static_cast<VulkanImage&>(image).GetArrayView(view);
        attachment.imageLayout = layout;
        attachment.loadOp = clear_value ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if (clear_value)
        {
            attachment.clearValue = *clear_value;
        }
        return attachment;
    };

    std::vector<VkRenderingAttachmentInfo> color_attachments;
    for (size_t i = 0; i < color_attachments_.size(); ++i)
    {
        ImageView view;
        view.srgb = ((srgb_color_mask_ >> i) & 1u) != 0;
        color_attachments.push_back(make_attachment(*color_attachments_[i], view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
    }
    VkRenderingAttachmentInfo depth_attachment = {};
    if (with_depth)
    {
        depth_attachment = make_attachment(*depth_attachment_, {}, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    }
    THROW_IF(color_attachments.empty() && !with_depth, "A draw without a color attachment needs a pipeline with depth");

    VkRenderingInfo rendering_info = {};
    rendering_info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering_info.renderArea.extent = extent;
    rendering_info.layerCount = layer_count;
    rendering_info.colorAttachmentCount = static_cast<uint32_t>(color_attachments.size());
    rendering_info.pColorAttachments = color_attachments.data();
    rendering_info.pDepthAttachment = with_depth ? &depth_attachment : nullptr;

    vkCmdBeginRendering(command_buffer_, &rendering_info);
    rendering_active_ = true;
    rendering_with_depth_ = with_depth;
}

void VulkanCommandBuffer::PrepareDraw()
{
    THROW_IF(!current_graphics_pipeline_, "A draw requires a graphics pipeline");
    THROW_IF(color_attachments_.empty() && !depth_attachment_, "A draw requires a render target");

    // The attachments must match the pipeline: one without depth draws without the depth attachment.
    bool const with_depth = depth_attachment_ && current_graphics_pipeline_->GetDesc().depth_enabled;
    if (!rendering_active_ || rendering_with_depth_ != with_depth)
    {
        BeginRendering(with_depth);
    }
    BindDescriptors(*current_graphics_pipeline_, VK_PIPELINE_BIND_POINT_GRAPHICS);
}

void VulkanCommandBuffer::ClearAttachment(ImagePtr const& image, VkClearValue const& clear_value)
{
    std::vector<ImagePtr> color_attachments;
    ImagePtr depth_attachment;
    (IsDepthImage(*image) ? depth_attachment : color_attachments.emplace_back()) = image;

    // Borrow the render target state for the clear.
    uint32_t srgb_color_mask = 0;
    std::swap(color_attachments_, color_attachments);
    std::swap(depth_attachment_, depth_attachment);
    std::swap(srgb_color_mask_, srgb_color_mask);
    BeginRendering(depth_attachment_ != nullptr, &clear_value);
    EndRendering();
    color_attachments_ = std::move(color_attachments);
    depth_attachment_ = std::move(depth_attachment);
    srgb_color_mask_ = srgb_color_mask;
}

void VulkanCommandBuffer::SetViewport(const Viewport& viewport)
{
    VkViewport vk_viewport{};
    vk_viewport.x = viewport.x;
    vk_viewport.y = viewport.y + viewport.height;
    vk_viewport.width = viewport.width;
    vk_viewport.height = -viewport.height;
    vk_viewport.minDepth = viewport.min_depth;
    vk_viewport.maxDepth = viewport.max_depth;

    vkCmdSetViewport(command_buffer_, 0, 1, &vk_viewport);
}

void VulkanCommandBuffer::SetScissor(const Rect& rect)
{
    VkRect2D vk_rect{};
    vk_rect.offset = {rect.x, rect.y};
    vk_rect.extent = {static_cast<uint32_t>(rect.width), static_cast<uint32_t>(rect.height)};

    vkCmdSetScissor(command_buffer_, 0, 1, &vk_rect);
}

void VulkanCommandBuffer::ClearImage(ImagePtr image, float r, float g, float b, float a)
{
    EndRendering();

    auto* vulkan_image = dynamic_cast<VulkanImage*>(image.get());
    THROW_IF(!vulkan_image, "Image does not belong to the Vulkan backend");
    THROW_IF(IsDepthImage(*image), "ClearImage only supports color images in the Vulkan backend");

    VkClearValue clear_value = {};
    clear_value.color = {{r, g, b, a}};
    if (vulkan_image->GetLayout() == ImageLayout::kRenderTarget)
    {
        ClearAttachment(image, clear_value);
        return;
    }
    CheckTransferClearLayout(*vulkan_image);

    VkImageSubresourceRange range{};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.baseMipLevel = 0;
    range.levelCount = vulkan_image->GetMipCount();
    range.baseArrayLayer = 0;
    range.layerCount = vulkan_image->GetArraySize();

    vkCmdClearColorImage(command_buffer_, vulkan_image->GetImage(), ToVkImageLayout(vulkan_image->GetLayout(), false),
        &clear_value.color, 1, &range);
}

void VulkanCommandBuffer::ClearDepthImage(ImagePtr image, float depth)
{
    EndRendering();

    auto* vulkan_image = dynamic_cast<VulkanImage*>(image.get());
    THROW_IF(!vulkan_image, "Image does not belong to the Vulkan backend");
    THROW_IF(!IsDepthImage(*image), "ClearDepthImage only supports depth images in the Vulkan backend");

    VkClearValue clear_value = {};
    clear_value.depthStencil = {depth, 0};
    if (vulkan_image->GetLayout() == ImageLayout::kRenderTarget)
    {
        ClearAttachment(image, clear_value);
        return;
    }
    CheckTransferClearLayout(*vulkan_image);

    VkImageSubresourceRange range{};
    range.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    range.baseMipLevel = 0;
    range.levelCount = vulkan_image->GetMipCount();
    range.baseArrayLayer = 0;
    range.layerCount = vulkan_image->GetArraySize();

    vkCmdClearDepthStencilImage(command_buffer_, vulkan_image->GetImage(), ToVkImageLayout(vulkan_image->GetLayout(), true),
        &clear_value.depthStencil, 1, &range);
}

void VulkanCommandBuffer::TransitionBarrier(ImagePtr image, ImageLayout layout_before, ImageLayout layout_after)
{
    TransitionBarrier(std::vector<ImagePtr>{image}, layout_before, layout_after);
}

void VulkanCommandBuffer::TransitionBarrier(std::vector<ImagePtr> const& images, ImageLayout layout_before,
    ImageLayout layout_after)
{
    EndRendering();

    std::vector<VkImageMemoryBarrier> barriers;
    barriers.reserve(images.size());

    for (ImagePtr const& image : images)
    {
        auto* vulkan_image = dynamic_cast<VulkanImage*>(image.get());
        THROW_IF(!vulkan_image, "Image does not belong to the Vulkan backend");

        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        bool is_depth = IsDepthImage(*image);
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        // An image without contents, such as a new backbuffer, is in no layout yet, whatever the caller calls it.
        barrier.oldLayout = vulkan_image->GetLayout() == ImageLayout::kUndefined
            ? VK_IMAGE_LAYOUT_UNDEFINED : ToVkImageLayout(layout_before, is_depth);
        barrier.newLayout = ToVkImageLayout(layout_after, is_depth);
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = vulkan_image->GetImage();
        barrier.subresourceRange.aspectMask = GetImageAspect(*image);
        barrier.subresourceRange.baseMipLevel = 0;
        barrier.subresourceRange.levelCount = vulkan_image->GetMipCount();
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = vulkan_image->GetArraySize();

        barriers.push_back(barrier);
        vulkan_image->SetLayout(layout_after);
    }

    if (!barriers.empty())
    {
        vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
            0, nullptr, 0, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
    }
}

void VulkanCommandBuffer::StorageBarrier(ImagePtr image)
{
    THROW_IF(!dynamic_cast<VulkanImage*>(image.get()), "Image does not belong to the Vulkan backend");
    FullBarrier();
}

void VulkanCommandBuffer::StorageBarrier(BufferPtr buffer)
{
    THROW_IF(!dynamic_cast<VulkanBuffer*>(buffer.get()), "Buffer does not belong to the Vulkan backend");
    FullBarrier();
}

void VulkanCommandBuffer::BuildBottomLevelAccelerationStructure(AccelerationStructure& acceleration_structure,
    std::vector<AccelerationStructureGeometryDesc> const& geometries)
{
    EndRendering();

    auto* bottom_level = dynamic_cast<VulkanAccelerationStructure*>(&acceleration_structure);
    THROW_IF(!bottom_level || bottom_level->GetType() != AccelerationStructureType::kBottomLevel,
        "acceleration structure is not a Vulkan BLAS");
    THROW_IF(geometries.empty(), "geometry list is empty");

    BufferPtr scratch_buffer = device_.CreateBuffer(bottom_level->GetBuildScratchSize(), 1,
        BufferFlags::kStorage | BufferFlags::kAccelerationStructureBuildInput);
    auto* scratch = dynamic_cast<VulkanBuffer*>(scratch_buffer.get());
    staging_buffers_.push_back(scratch_buffer);

    std::vector<VkAccelerationStructureGeometryKHR> vk_geometries;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR const*> range_ptrs;
    vk_geometries.reserve(geometries.size());
    ranges.reserve(geometries.size());
    range_ptrs.reserve(geometries.size());

    for (AccelerationStructureGeometryDesc const& geometry : geometries)
    {
        vk_geometries.push_back(ToVkGeometryDesc(geometry));

        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = geometry.index_count / 3;
        range.primitiveOffset = 0;
        range.firstVertex = 0;
        range.transformOffset = 0;
        ranges.push_back(range);
    }

    for (VkAccelerationStructureBuildRangeInfoKHR const& range : ranges)
    {
        range_ptrs.push_back(&range);
    }

    FullBarrier();

    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build_info.dstAccelerationStructure = bottom_level->GetHandle();
    build_info.geometryCount = static_cast<uint32_t>(vk_geometries.size());
    build_info.pGeometries = vk_geometries.data();
    build_info.scratchData.deviceAddress = scratch->GetGpuAddress();

    auto vk_cmd_build = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(vkGetDeviceProcAddr(device_
                                                                                                          .GetDevice(),
        "vkCmdBuildAccelerationStructuresKHR"));
    THROW_IF(!vk_cmd_build, "vkCmdBuildAccelerationStructuresKHR is unavailable");

    vk_cmd_build(command_buffer_, 1, &build_info, range_ptrs.data());
    FullBarrier();
}

void VulkanCommandBuffer::BuildTopLevelAccelerationStructure(AccelerationStructure& acceleration_structure,
    std::vector<AccelerationStructureInstanceDesc> const& instances)
{
    EndRendering();

    auto* top_level = dynamic_cast<VulkanAccelerationStructure*>(&acceleration_structure);
    THROW_IF(!top_level || top_level->GetType() != AccelerationStructureType::kTopLevel,
        "acceleration structure is not a Vulkan TLAS");
    THROW_IF(instances.empty(), "instance list is empty");

    BufferPtr scratch_buffer = device_.CreateBuffer(top_level->GetBuildScratchSize(), 1,
        BufferFlags::kStorage | BufferFlags::kAccelerationStructureBuildInput);
    auto* scratch = dynamic_cast<VulkanBuffer*>(scratch_buffer.get());
    staging_buffers_.push_back(scratch_buffer);

    std::vector<VkAccelerationStructureInstanceKHR> vk_instances;
    vk_instances.reserve(instances.size());
    for (AccelerationStructureInstanceDesc const& instance : instances)
    {
        vk_instances.push_back(ToVkInstanceDesc(instance));
    }

    uint64_t instance_data_size = vk_instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
    BufferPtr upload_buffer = device_.CreateBuffer(instance_data_size, 1, BufferFlags::kCpuAccess);
    std::memcpy(upload_buffer->Map(), vk_instances.data(), instance_data_size);
    upload_buffer->Unmap();

    BufferPtr instance_buffer = device_.CreateBuffer(instance_data_size, 1,
        BufferFlags::kAccelerationStructureBuildInput);
    CopyBuffer(upload_buffer, 0, instance_buffer, 0, instance_data_size);
    staging_buffers_.push_back(upload_buffer);
    staging_buffers_.push_back(instance_buffer);

    VkAccelerationStructureGeometryKHR geometry = CreateTopLevelGeometryDesc(*instance_buffer);
    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = static_cast<uint32_t>(vk_instances.size());
    range.primitiveOffset = 0;
    range.firstVertex = 0;
    range.transformOffset = 0;
    VkAccelerationStructureBuildRangeInfoKHR const* range_ptr = &range;

    VkAccelerationStructureBuildGeometryInfoKHR build_info{};
    build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build_info.dstAccelerationStructure = top_level->GetHandle();
    build_info.geometryCount = 1;
    build_info.pGeometries = &geometry;
    build_info.scratchData.deviceAddress = scratch->GetGpuAddress();

    auto vk_cmd_build = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(vkGetDeviceProcAddr(device_
                                                                                                          .GetDevice(),
        "vkCmdBuildAccelerationStructuresKHR"));
    THROW_IF(!vk_cmd_build, "vkCmdBuildAccelerationStructuresKHR is unavailable");

    vk_cmd_build(command_buffer_, 1, &build_info, &range_ptr);
    FullBarrier();
}

void VulkanCommandBuffer::CopyBuffer(BufferPtr src, uint64_t src_offset, BufferPtr dst, uint64_t dst_offset,
    uint64_t size)
{
    EndRendering();

    auto* vulkan_src = dynamic_cast<VulkanBuffer*>(src.get());
    auto* vulkan_dst = dynamic_cast<VulkanBuffer*>(dst.get());
    THROW_IF(!vulkan_src || !vulkan_dst, "Buffer does not belong to the Vulkan backend");

    VkBufferCopy copy_region{};
    copy_region.srcOffset = src_offset;
    copy_region.dstOffset = dst_offset;
    copy_region.size = size;

    // The copy waits for what came before it, and what follows sees its result, without explicit barriers.
    FullBarrier();
    vkCmdCopyBuffer(command_buffer_, vulkan_src->GetBuffer(), vulkan_dst->GetBuffer(), 1, &copy_region);
    FullBarrier();
    // Keep the source alive until the copy has executed, so the caller may release an upload buffer now.
    staging_buffers_.push_back(std::move(src));
}

void VulkanCommandBuffer::CopyBufferToImage(ImagePtr dst, BufferPtr src)
{
    EndRendering();

    auto* vulkan_dst = dynamic_cast<VulkanImage*>(dst.get());
    auto* vulkan_src = dynamic_cast<VulkanBuffer*>(src.get());
    THROW_IF(!vulkan_dst || !vulkan_src, "Resource does not belong to the Vulkan backend");

    // The rows of the buffer start at multiples of 256 bytes, as Direct3D 12 requires.
    constexpr uint32_t kRowAlignment = 256;
    FormatBlock const block = GetFormatBlock(dst->GetFormat());
    uint32_t const row_size = (dst->GetWidth() + block.size - 1) / block.size * block.bytes;
    uint32_t const row_pitch = (row_size + kRowAlignment - 1) / kRowAlignment * kRowAlignment;
    THROW_IF(row_pitch % block.bytes != 0, "Image format does not support copies from buffers");

    VkBufferImageCopy region{};
    region.bufferRowLength = row_pitch / block.bytes * block.size;
    region.imageSubresource.aspectMask = GetImageAspect(*dst);
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {vulkan_dst->GetWidth(), vulkan_dst->GetHeight(), 1};

    vkCmdCopyBufferToImage(command_buffer_, vulkan_src->GetBuffer(), vulkan_dst->GetImage(),
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void VulkanCommandBuffer::UploadImage(ImagePtr dst, void const* data, size_t data_size, uint32_t mip_level,
    uint32_t array_layer)
{
    EndRendering();

    auto* vulkan_dst = dynamic_cast<VulkanImage*>(dst.get());
    THROW_IF(!vulkan_dst, "Image does not belong to the Vulkan backend");
    THROW_IF(!data || data_size == 0, "Image upload data is empty");
    THROW_IF(mip_level >= dst->GetMipCount(), "Image upload mip level is out of range");
    THROW_IF(array_layer >= dst->GetArraySize(), "Image upload array layer is out of range");

    uint32_t const width = MipExtent(dst->GetWidth(), mip_level);
    uint32_t const height = MipExtent(dst->GetHeight(), mip_level);
    FormatBlock const block = GetFormatBlock(dst->GetFormat());
    size_t const row_size = size_t((width + block.size - 1) / block.size) * block.bytes;
    uint32_t const num_rows = (height + block.size - 1) / block.size;
    THROW_IF(data_size < row_size * num_rows, "Source image data is too small");

    // Copy a large image in bands of rows that fit into an upload page. The offset of a copy is a
    // multiple of the block size, which is not a power of two for the three-channel formats.
    uint32_t const band_rows = static_cast<uint32_t>((VulkanUploadPool::kPageSize - block.bytes) / row_size);
    auto const* src_data = static_cast<uint8_t const*>(data);
    for (uint32_t first_row = 0; first_row < num_rows; first_row += band_rows)
    {
        uint32_t const rows = (std::min)(band_rows, num_rows - first_row);
        VulkanUploadPool::Allocation const upload = device_.GetUploadPool().Allocate(row_size * rows + block.bytes, 256);
        uint64_t const padding = (block.bytes - upload.offset % block.bytes) % block.bytes;
        std::memcpy(upload.data + padding, src_data + row_size * first_row, row_size * rows);

        VkBufferImageCopy region{};
        region.bufferOffset = upload.offset + padding;
        region.imageSubresource.aspectMask = GetImageAspect(*dst);
        region.imageSubresource.mipLevel = mip_level;
        region.imageSubresource.baseArrayLayer = array_layer;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = {0, static_cast<int32_t>(first_row * block.size), 0};
        region.imageExtent = {width, (std::min)(rows * block.size, height - first_row * block.size), 1};

        vkCmdCopyBufferToImage(command_buffer_, upload.page->resource->GetBuffer(), vulkan_dst->GetImage(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        if (upload_pages_.empty() || upload_pages_.back() != upload.page)
        {
            upload_pages_.push_back(upload.page);
        }
    }
}

void VulkanCommandBuffer::CopyImage(ImagePtr dst, ImagePtr src)
{
    EndRendering();

    auto* vulkan_dst = dynamic_cast<VulkanImage*>(dst.get());
    auto* vulkan_src = dynamic_cast<VulkanImage*>(src.get());
    THROW_IF(!vulkan_dst || !vulkan_src, "Image does not belong to the Vulkan backend");

    VkImageCopy region{};
    region.srcSubresource.aspectMask = GetImageAspect(*src);
    region.srcSubresource.layerCount = 1;
    region.dstSubresource.aspectMask = GetImageAspect(*dst);
    region.dstSubresource.layerCount = 1;
    region.extent = {vulkan_dst->GetWidth(), vulkan_dst->GetHeight(), 1};

    vkCmdCopyImage(command_buffer_, vulkan_src->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        vulkan_dst->GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

}  // namespace gpu
