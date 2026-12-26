#include "render/vulkan/texture_table.h"

#include "core/require.h"
#include "render/vulkan/uploader.h"

namespace render::vulkan {

core::Result<std::unique_ptr<TextureTable>> TextureTable::create(Memory &memory, Copies &copies, int anisotropy)
{
    std::unique_ptr<TextureTable> t(new TextureTable(memory, anisotropy));
    const VkDevice device = memory.device().handle;

    VkDescriptorSetLayoutBinding binding{};
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = kRoom;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                           VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo more{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    more.bindingCount = 1;
    more.pBindingFlags = &flags;
    VkDescriptorSetLayoutCreateInfo layout{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.pNext = &more;
    layout.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layout.bindingCount = 1;
    layout.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(device, &layout, nullptr, &t->layout_) != VK_SUCCESS) return core::Error{"no room for the texture table"};

    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kRoom};
    VkDescriptorPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    VkDescriptorSetAllocateInfo set{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorSetCount = 1;
    set.pSetLayouts = &t->layout_;
    if (vkCreateDescriptorPool(device, &pool, nullptr, &t->pool_) != VK_SUCCESS) return core::Error{"no room for the texture table"};
    set.descriptorPool = t->pool_;
    if (vkAllocateDescriptorSets(device, &set, &t->set_) != VK_SUCCESS) return core::Error{"no room for the texture table"};

    if (const auto made = t->add_stand_ins(memory, copies); !made) return core::Error{made.error()};
    return t;
}

TextureTable::~TextureTable()
{
    const VkDevice device = memory_.device().handle;
    for (const auto &[kind, sampler] : samplers_) vkDestroySampler(device, sampler, nullptr);
    if (pool_) vkDestroyDescriptorPool(device, pool_, nullptr);
    if (layout_) vkDestroyDescriptorSetLayout(device, layout_, nullptr);
}

VkSampler TextureTable::sampler(const SamplerKind &kind)
{
    VkSampler &s = samplers_[kind];
    if (s) return s;
    VkSamplerCreateInfo info{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    const Reading how = reading_of(kind);
    info.magFilter = how.smooth_large ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = how.smooth_small ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode = how.blend_levels ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = kind.repeats_u ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeV = kind.repeats_v ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.mipLodBias = bias_of(kind);
    info.maxLod = how.largest_alone ? 0.0f : VK_LOD_CLAMP_NONE;
    info.anisotropyEnable = anisotropy_of(kind) > 1;
    info.maxAnisotropy = anisotropy_of(kind);
    core::require(vkCreateSampler(memory_.device().handle, &info, nullptr, &s) == VK_SUCCESS, "a sampler cannot be made");
    return s;
}

void TextureTable::write(std::uint32_t slot, const Slot &what)
{
    VkDescriptorImageInfo image{};
    image.sampler = sampler(what.sampler);
    image.imageView = own(*what.image).view();
    image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet w{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set_;
    w.dstArrayElement = slot;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &image;
    vkUpdateDescriptorSets(memory_.device().handle, 1, &w, 0, nullptr);
}

void TextureTable::drop_samplers()
{
    for (const auto &[kind, sampler] : samplers_) vkDestroySampler(memory_.device().handle, sampler, nullptr);
    samplers_.clear();
}

} // namespace render::vulkan
