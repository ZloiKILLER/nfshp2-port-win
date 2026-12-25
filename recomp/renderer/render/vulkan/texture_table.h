// The texture table as one array the shaders index: a slot is its place there.
#pragma once
#include <map>
#include <memory>

#include "render/card/texture_table.h"
#include "render/vulkan/memory.h"

namespace render::vulkan {

class Copies;

class TextureTable final : public render::TextureTable {
public:
    static core::Result<std::unique_ptr<TextureTable>> create(Memory &memory, Copies &copies, int anisotropy);
    ~TextureTable() override;

    VkDescriptorSetLayout layout() const { return layout_; }
    VkDescriptorSet set() const { return set_; }

private:
    TextureTable(Memory &memory, int anisotropy) : render::TextureTable(anisotropy), memory_(memory) {}
    void write(std::uint32_t slot, const Slot &what) override;
    void drop_samplers() override;
    VkSampler sampler(const SamplerKind &kind);

    Memory &memory_;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    std::map<SamplerKind, VkSampler> samplers_;
};

} // namespace render::vulkan
