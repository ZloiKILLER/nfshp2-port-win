// The card's memory by blocks, and the buffers and pictures that live in it. Both free themselves.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "core/result.h"
#include "render/card/memory.h"
#include "render/card/range_allocator.h"
#include "render/vulkan/device.h"

namespace render::vulkan {

VkFormat vk_format(Format format);
Format format_of(VkFormat format);      // none: not one of ours

class Memory;

struct Allocation {
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    std::byte *mapped = nullptr;        // of the first byte; null: not visible to the processor
    int block = -1;                     // -1: memory of its own
    std::uint32_t pool = 0;
};

class Buffer final : public render::Buffer {
public:
    Buffer(Memory &memory, VkBuffer handle, const Allocation &place, VkDeviceSize size);
    ~Buffer() override;
    VkBuffer handle() const { return handle_; }

private:
    Memory &memory_;
    VkBuffer handle_;
    Allocation place_;
};
inline VkBuffer handle_of(const render::Buffer &b) { return static_cast<const Buffer &>(b).handle(); }
inline VkBuffer handle_of(const render::Buffer *b) { return b ? handle_of(*b) : VK_NULL_HANDLE; }

struct ImageState {                     // where the frame's commands left it (vulkan/commands.h)
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 stages = 0;
    VkAccessFlags2 access = 0;
};

class Image final : public render::Image {
public:
    Image(Memory &memory, const ImageInfo &info, VkImage handle, const Allocation &place, bool own = true);      // own false: the window's
    ~Image() override;

    VkImage handle() const { return handle_; }
    VkImageAspectFlags aspect() const;                  // all it has
    // How a shader finds it: a picture that is stored into is never brought into the layout that is best for reading.
    VkImageLayout read_layout() const;
    VkImageView view();                                 // the whole of it, to sample (of a depth picture its depth alone)
    VkImageView view_of(std::uint32_t level, std::uint32_t layer);              // one level and layer, to draw or store into

    ImageState state;

private:
    VkImageView make_view(VkImageViewType type, VkImageAspectFlags aspect, std::uint32_t level, std::uint32_t levels, std::uint32_t layer,
                          std::uint32_t layers);
    Memory &memory_;
    VkImage handle_;
    Allocation place_;
    VkImageView whole_ = VK_NULL_HANDLE;
    bool own_;
    std::vector<VkImageView> parts_;                    // by layer x levels + level
};
inline Image &own(render::Image &i) { return static_cast<Image &>(i); }

class Memory final : public render::Memory {
public:
    explicit Memory(Device &device) : device_(device) {}
    ~Memory() override;

    core::Result<std::shared_ptr<render::Buffer>> buffer(std::uint64_t size, std::uint32_t use, MemoryKind kind) override;
    core::Result<std::shared_ptr<render::Image>> image(const ImageInfo &info) override;
    std::uint64_t used() const override;
    std::uint32_t largest_picture() const override { return device_.properties.limits.maxImageDimension2D; }

    Device &device() { return device_; }

private:
    friend class Buffer;
    friend class Image;
    struct Block {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        std::byte *mapped = nullptr;
        RangeAllocator places;
    };
    core::Result<Allocation> allocate(const VkMemoryRequirements &needs, MemoryKind kind, bool for_image);
    // Under the lock:
    core::Result<Allocation> take(const VkMemoryRequirements &needs, std::uint32_t type, bool for_image);
    core::Result<VkDeviceMemory> allocate_whole(VkDeviceSize size, std::uint32_t type, std::byte *&mapped);
    void free(const Allocation &place);

    Device &device_;
    mutable std::mutex lock_;
    std::vector<std::vector<Block>> pools_ = std::vector<std::vector<Block>>(VK_MAX_MEMORY_TYPES * 2);  // by type x 2 + (1: pictures)
    std::uint64_t used_ = 0;
    bool told_of_refusal_ = false;
};

} // namespace render::vulkan
