#include "vulkan_descriptor_set.hpp"

#include "vulkan_acceleration_structure.hpp"
#include "vulkan_buffer.hpp"
#include "vulkan_device.hpp"
#include "vulkan_exception.hpp"
#include "vulkan_image.hpp"
#include "vulkan_sampler.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace gpu
{
namespace
{
std::string BindingName(uint32_t binding, uint32_t space)
{
    return "(binding = " + std::to_string(binding) + ", space = " + std::to_string(space) + ")";
}

char const* ResourceTypeName(ShaderResourceType type)
{
    switch (type)
    {
    case ShaderResourceType::kBuffer:
        return "a buffer";
    case ShaderResourceType::kImage:
        return "an image";
    case ShaderResourceType::kSampler:
        return "a sampler";
    case ShaderResourceType::kAccelerationStructure:
        return "an acceleration-structure";
    }

    return "a known";
}
}  // namespace

void VulkanDescriptorResource::ReleaseDescriptors()
{
    std::vector<VulkanDescriptorSet*> const descriptor_sets = std::move(descriptor_sets_);
    descriptor_sets_.clear();
    for (VulkanDescriptorSet* descriptor_set : descriptor_sets)
    {
        descriptor_set->OnResourceDestroyed(*this);
    }
}

void VulkanDescriptorResource::RefreshDescriptors()
{
    for (VulkanDescriptorSet* descriptor_set : descriptor_sets_)
    {
        descriptor_set->OnResourceChanged(*this);
    }
}

VulkanDescriptorSetInstance::VulkanDescriptorSetInstance(VulkanDevice& device, VulkanPipelineLayout const& layout)
    : device_(device)
{
    std::vector<VkDescriptorPoolSize> pool_sizes;
    for (VulkanBinding const& binding : layout.GetBindings())
    {
        if (binding.descriptor_type == ShaderDescriptorType::kDescriptorTable)
        {
            pool_sizes.push_back({binding.vk_descriptor_type, binding.descriptor_count});
        }
    }
    if (pool_sizes.empty())
    {
        return;
    }

    std::vector<VkDescriptorSetLayout> const& set_layouts = layout.GetDescriptorSetLayouts();
    VkDescriptorPoolCreateInfo pool_info = {};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = static_cast<uint32_t>(set_layouts.size());
    pool_info.poolSizeCount = static_cast<uint32_t>(pool_sizes.size());
    pool_info.pPoolSizes = pool_sizes.data();
    VkResult status = vkCreateDescriptorPool(device_.GetDevice(), &pool_info, nullptr, &descriptor_pool_);
    VK_THROW_IF_FAILED(status, "Failed to create Vulkan descriptor pool");

    descriptor_sets_.resize(set_layouts.size(), VK_NULL_HANDLE);
    VkDescriptorSetAllocateInfo allocate_info = {};
    allocate_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate_info.descriptorPool = descriptor_pool_;
    allocate_info.descriptorSetCount = static_cast<uint32_t>(set_layouts.size());
    allocate_info.pSetLayouts = set_layouts.data();
    status = vkAllocateDescriptorSets(device_.GetDevice(), &allocate_info, descriptor_sets_.data());
    if (status != VK_SUCCESS)
    {
        vkDestroyDescriptorPool(device_.GetDevice(), descriptor_pool_, nullptr);
    }
    VK_THROW_IF_FAILED(status, "Failed to allocate Vulkan descriptor sets");
}

VulkanDescriptorSetInstance::~VulkanDescriptorSetInstance()
{
    if (descriptor_pool_ != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(device_.GetDevice(), descriptor_pool_, nullptr);
    }
}

VulkanDescriptorSet::VulkanDescriptorSet(VulkanDevice& device, VulkanPipelineLayout const& layout)
    : device_(device), layout_(layout)
{
    for (VulkanBinding const& binding : layout.GetBindings())
    {
        if (binding.descriptor_type == ShaderDescriptorType::kDescriptorTable)
        {
            slots_.push_back({binding});
        }
    }
}

VulkanDescriptorSet::~VulkanDescriptorSet()
{
    Clear();
}

void VulkanDescriptorSet::BindBuffer(Buffer& buffer, uint32_t binding, uint32_t space)
{
    auto* vulkan_buffer = dynamic_cast<VulkanBuffer*>(&buffer);
    THROW_IF(!vulkan_buffer, "Buffer does not belong to the Vulkan backend");

    if (Slot* slot = FindSlot(binding, space, ShaderResourceType::kBuffer, "BindBuffer"))
    {
        Element element;
        element.resource = vulkan_buffer;
        element.buffer = vulkan_buffer;
        element.bound = true;
        Bind(*slot, {element});
    }
}

void VulkanDescriptorSet::BindImage(Image& image, uint32_t binding, uint32_t space)
{
    BindImage(image, ImageView{}, binding, space);
}

void VulkanDescriptorSet::BindImage(Image& image, ImageView const& view, uint32_t binding, uint32_t space)
{
    if (Slot* slot = FindSlot(binding, space, ShaderResourceType::kImage, "BindImage"))
    {
        Bind(*slot, {MakeImageElement(image, view, slot->binding)});
    }
}

void VulkanDescriptorSet::BindImageArray(std::vector<ImageDescriptor> const& images, uint32_t binding, uint32_t space)
{
    Slot* const slot = FindSlot(binding, space, ShaderResourceType::kImage, "BindImageArray");
    if (!slot)
    {
        return;
    }

    std::vector<Element> elements;
    elements.reserve(images.size());
    for (ImageDescriptor const& image_descriptor : images)
    {
        if (!image_descriptor.image)
        {
            throw std::runtime_error("VulkanDescriptorSet::BindImageArray: image descriptor is null");
        }
        elements.push_back(MakeImageElement(*image_descriptor.image, image_descriptor.view, slot->binding));
    }
    Bind(*slot, std::move(elements));
}

void VulkanDescriptorSet::BindSampler(Sampler& sampler, uint32_t binding, uint32_t space)
{
    auto* vulkan_sampler = dynamic_cast<VulkanSampler*>(&sampler);
    THROW_IF(!vulkan_sampler, "Sampler does not belong to the Vulkan backend");

    if (Slot* slot = FindSlot(binding, space, ShaderResourceType::kSampler, "BindSampler"))
    {
        Element element;
        element.image.sampler = vulkan_sampler->GetSampler();
        element.bound = true;
        Bind(*slot, {element});
    }
}

void VulkanDescriptorSet::BindAccelerationStructure(AccelerationStructure& acceleration_structure, uint32_t binding,
    uint32_t space)
{
    auto* vulkan_acceleration_structure = dynamic_cast<VulkanAccelerationStructure*>(&acceleration_structure);
    THROW_IF(!vulkan_acceleration_structure, "Acceleration structure does not belong to the Vulkan backend");

    if (Slot* slot = FindSlot(binding, space, ShaderResourceType::kAccelerationStructure, "BindAccelerationStructure"))
    {
        Element element;
        element.resource = vulkan_acceleration_structure;
        element.acceleration_structure = vulkan_acceleration_structure->GetHandle();
        element.bound = true;
        Bind(*slot, {element});
    }
}

void VulkanDescriptorSet::Clear()
{
    for (auto const& [resource, count] : resource_uses_)
    {
        resource->UnregisterDescriptorSet(*this);
    }
    resource_uses_.clear();
    for (Slot& slot : slots_)
    {
        slot.elements.clear();
    }
}

void VulkanDescriptorSet::OnResourceDestroyed(VulkanDescriptorResource& resource)
{
    resource_uses_.erase(&resource);
    for (Slot& slot : slots_)
    {
        for (Element& element : slot.elements)
        {
            if (element.resource == &resource)
            {
                element = {};
            }
        }
    }
}

void VulkanDescriptorSet::OnResourceChanged(VulkanDescriptorResource& resource)
{
    for (Slot& slot : slots_)
    {
        for (Element const& element : slot.elements)
        {
            if (element.resource == &resource)
            {
                ++slot.version;
                break;
            }
        }
    }
}

VulkanDescriptorSetInstancePtr VulkanDescriptorSet::GetInstance()
{
    auto is_current = [this](VulkanDescriptorSetInstance const& instance)
    {
        for (size_t i = 0; i < slots_.size(); ++i)
        {
            if (instance.versions_[i] != slots_[i].version)
            {
                return false;
            }
        }
        return true;
    };

    if (current_instance_ < instances_.size() && is_current(*instances_[current_instance_]))
    {
        return instances_[current_instance_];
    }

    // Only this object refers to an instance that no command buffer uses.
    size_t index = 0;
    while (index < instances_.size() && instances_[index].use_count() != 1)
    {
        ++index;
    }
    if (index == instances_.size())
    {
        auto instance = std::make_shared<VulkanDescriptorSetInstance>(device_, layout_);
        instance->versions_.resize(slots_.size(), 0);
        instances_.push_back(std::move(instance));
    }

    VulkanDescriptorSetInstance& instance = *instances_[index];
    for (size_t i = 0; i < slots_.size(); ++i)
    {
        if (instance.versions_[i] != slots_[i].version)
        {
            Write(instance, slots_[i]);
            instance.versions_[i] = slots_[i].version;
        }
    }
    current_instance_ = index;
    return instances_[index];
}

VulkanDescriptorSet::Slot* VulkanDescriptorSet::FindSlot(uint32_t binding, uint32_t space,
    ShaderResourceType resource_type, char const* caller)
{
    for (Slot& slot : slots_)
    {
        if (slot.binding.binding != binding || slot.binding.set != space)
        {
            continue;
        }

        if (slot.binding.resource_type != resource_type)
        {
            throw std::runtime_error(std::string("VulkanDescriptorSet::") + caller + ": pipeline binding "
                + BindingName(binding, space) + " is not " + ResourceTypeName(resource_type) + " binding");
        }
        return &slot;
    }

    if (skip_missing_bindings_)
        return nullptr;
    throw std::runtime_error("VulkanDescriptorSet: pipeline layout binding " + BindingName(binding, space)
        + " was not found");
}

void VulkanDescriptorSet::Bind(Slot& slot, std::vector<Element> elements)
{
    if (elements.size() != slot.binding.descriptor_count)
    {
        throw std::runtime_error(
            "VulkanDescriptorSet: descriptor count does not match pipeline layout binding count");
    }

    for (Element const& element : elements)
    {
        if (element.resource && ++resource_uses_[element.resource] == 1)
        {
            element.resource->RegisterDescriptorSet(*this);
        }
    }
    for (Element const& element : slot.elements)
    {
        if (element.resource && --resource_uses_[element.resource] == 0)
        {
            resource_uses_.erase(element.resource);
            element.resource->UnregisterDescriptorSet(*this);
        }
    }
    slot.elements = std::move(elements);
    ++slot.version;
}

VulkanDescriptorSet::Element VulkanDescriptorSet::MakeImageElement(Image& image, ImageView const& view,
    VulkanBinding const& binding) const
{
    auto* vulkan_image = dynamic_cast<VulkanImage*>(&image);
    THROW_IF(!vulkan_image, "Image does not belong to the Vulkan backend");

    Element element;
    element.resource = vulkan_image;
    element.bound = true;
    if (binding.vk_descriptor_type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
    {
        element.image.imageView = vulkan_image->GetArrayView(view);
        element.image.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    }
    else
    {
        element.image.imageView = vulkan_image->GetView(view);
        element.image.imageLayout = ToVkImageLayout(ImageLayout::kShaderRead, IsDepthImage(image));
    }
    return element;
}

void VulkanDescriptorSet::Write(VulkanDescriptorSetInstance& instance, Slot const& slot) const
{
    std::vector<VkDescriptorImageInfo> image_infos(slot.elements.size());
    std::vector<VkDescriptorBufferInfo> buffer_infos(slot.elements.size());
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> acceleration_structure_infos(slot.elements.size());
    std::vector<VkWriteDescriptorSet> writes;

    for (size_t i = 0; i < slot.elements.size(); ++i)
    {
        Element const& element = slot.elements[i];
        if (!element.bound)
        {
            continue;
        }

        bool const extends_last_write = !writes.empty() && !element.acceleration_structure
            && writes.back().dstArrayElement + writes.back().descriptorCount == i;
        if (extends_last_write)
        {
            ++writes.back().descriptorCount;
        }
        else
        {
            VkWriteDescriptorSet write = {};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = instance.descriptor_sets_[slot.binding.set];
            write.dstBinding = slot.binding.binding;
            write.dstArrayElement = static_cast<uint32_t>(i);
            write.descriptorCount = 1;
            write.descriptorType = slot.binding.vk_descriptor_type;
            write.pImageInfo = &image_infos[i];
            write.pBufferInfo = &buffer_infos[i];
            writes.push_back(write);
        }

        image_infos[i] = element.image;
        if (element.buffer)
        {
            buffer_infos[i] = {element.buffer->GetBuffer(), 0, element.buffer->GetSize()};
        }
        if (element.acceleration_structure)
        {
            VkWriteDescriptorSetAccelerationStructureKHR& info = acceleration_structure_infos[i];
            info.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
            info.accelerationStructureCount = 1;
            info.pAccelerationStructures = &element.acceleration_structure;
            writes.back().pNext = &info;
        }
    }

    if (!writes.empty())
    {
        vkUpdateDescriptorSets(device_.GetDevice(), static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }
}

}  // namespace gpu
