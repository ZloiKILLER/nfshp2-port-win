#include "render/vulkan/memory.h"

#include <algorithm>
#include <utility>

#include "core/log.h"
#include "core/require.h"

namespace render::vulkan {
namespace {

constexpr VkDeviceSize kBlock = VkDeviceSize{64} << 20;
constexpr VkDeviceSize kOwnMemory = VkDeviceSize{24} << 20;             // from here on an object gets memory of its own
// Kinds a program may use only if it asked for them when it started the card (AMD lists the second and third with the others).
constexpr VkMemoryPropertyFlags kNotOurs = VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;

VkMemoryPropertyFlags must_have(MemoryKind kind)
{
    switch (kind) {
    case MemoryKind::card: return 0;                    // the processor's will do if the card has no more
    case MemoryKind::written:
    case MemoryKind::staging: return VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    case MemoryKind::read_back: return VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
    return 0;
}

VkMemoryPropertyFlags good_to_have(MemoryKind kind)
{
    switch (kind) {
    case MemoryKind::card:
    case MemoryKind::written: return VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    case MemoryKind::read_back: return VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    default: return 0;
    }
}

VkBufferUsageFlags usage_of_buffer(std::uint32_t use)
{
    VkBufferUsageFlags out = 0;
    if (use & BufferUse::vertices) out |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (use & BufferUse::indices) out |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (use & BufferUse::storage) out |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (use & BufferUse::uniform) out |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (use & BufferUse::draw_commands) out |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (use & BufferUse::copied_from) out |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (use & BufferUse::copied_to) out |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    return out;
}

VkImageUsageFlags usage_of_image(const ImageInfo &info)
{
    VkImageUsageFlags out = 0;
    if (info.use & ImageUse::drawn_into) out |= info.format == Format::depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (info.use & ImageUse::sampled) out |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (info.use & ImageUse::stored) out |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (info.use & ImageUse::copied_from) out |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (info.use & ImageUse::copied_to) out |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return out;
}

} // namespace

VkFormat vk_format(Format format)
{
    switch (format) {
    case Format::none: return VK_FORMAT_UNDEFINED;
    case Format::rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::bgra8: return VK_FORMAT_B8G8R8A8_UNORM;
    case Format::rg8: return VK_FORMAT_R8G8_UNORM;
    case Format::r8: return VK_FORMAT_R8_UNORM;
    case Format::rgba10: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case Format::bgra10: return VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    case Format::rgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::rg16f: return VK_FORMAT_R16G16_SFLOAT;
    case Format::r32f: return VK_FORMAT_R32_SFLOAT;
    case Format::rgb11f: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case Format::depth: return VK_FORMAT_D32_SFLOAT_S8_UINT;
    }
    return VK_FORMAT_UNDEFINED;
}

Format format_of(VkFormat format)
{
    for (const Format f : {Format::rgba8, Format::bgra8, Format::rgba10, Format::bgra10, Format::rgba16f})
        if (vk_format(f) == format) return f;
    return Format::none;
}

Buffer::Buffer(Memory &memory, VkBuffer handle, const Allocation &place, VkDeviceSize size)
    : render::Buffer(size), memory_(memory), handle_(handle), place_(place)
{
    if (place.mapped) mapped_ = {place.mapped, static_cast<std::size_t>(size)};
}

Buffer::~Buffer()
{
    vkDestroyBuffer(memory_.device_.handle, handle_, nullptr);
    memory_.free(place_);
}

Image::Image(Memory &memory, const ImageInfo &info, VkImage handle, const Allocation &place, bool own)
    : render::Image(info), memory_(memory), handle_(handle), place_(place), own_(own), parts_(std::size_t{info.levels} * info.layers, VK_NULL_HANDLE) {}

Image::~Image()
{
    for (VkImageView v : parts_)
        if (v) vkDestroyImageView(memory_.device_.handle, v, nullptr);
    if (whole_) vkDestroyImageView(memory_.device_.handle, whole_, nullptr);
    if (!own_) return;
    vkDestroyImage(memory_.device_.handle, handle_, nullptr);
    memory_.free(place_);
}

VkImageAspectFlags Image::aspect() const
{
    if (info_.format == Format::depth) return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

VkImageLayout Image::read_layout() const
{
    if (info_.format == Format::depth) return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    return (info_.use & ImageUse::stored) != 0 ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

VkImageView Image::make_view(VkImageViewType type, VkImageAspectFlags part, std::uint32_t level, std::uint32_t levels, std::uint32_t layer,
                             std::uint32_t layers)
{
    VkImageViewCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = handle_;
    info.viewType = type;
    info.format = vk_format(info_.format);
    info.subresourceRange = {part, level, levels, layer, layers};
    VkImageView view = VK_NULL_HANDLE;
    core::require(vkCreateImageView(memory_.device_.handle, &info, nullptr, &view) == VK_SUCCESS, "a view of a picture cannot be made");
    return view;
}

VkImageView Image::view()
{
    if (!whole_) {
        const VkImageAspectFlags part = aspect() & VK_IMAGE_ASPECT_DEPTH_BIT ? VkImageAspectFlags{VK_IMAGE_ASPECT_DEPTH_BIT} : aspect();
        const VkImageViewType type = info_.cube ? VK_IMAGE_VIEW_TYPE_CUBE : info_.layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        whole_ = make_view(type, part, 0, info_.levels, 0, info_.layers);
    }
    return whole_;
}

VkImageView Image::view_of(std::uint32_t level, std::uint32_t layer)
{
    VkImageView &v = parts_[std::size_t{layer} * info_.levels + level];
    if (!v) v = make_view(VK_IMAGE_VIEW_TYPE_2D, aspect(), level, 1, layer, 1);
    return v;
}

Memory::~Memory()
{
    for (const auto &pool : pools_)
        for (const Block &b : pool) vkFreeMemory(device_.handle, b.memory, nullptr);
}

std::uint64_t Memory::used() const
{
    std::lock_guard hold(lock_);
    return used_;
}

core::Result<VkDeviceMemory> Memory::allocate_whole(VkDeviceSize size, std::uint32_t type, std::byte *&mapped)
{
    VkMemoryAllocateInfo info{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = size;
    info.memoryTypeIndex = type;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    const VkResult r = vkAllocateMemory(device_.handle, &info, nullptr, &memory);
    if (r != VK_SUCCESS) return core::Error{"no " + std::to_string(size >> 20) + " MB of the card's memory: " + result_text(r)};
    if ((device_.memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) {
        void *at = nullptr;
        if (vkMapMemory(device_.handle, memory, 0, VK_WHOLE_SIZE, 0, &at) != VK_SUCCESS) {
            vkFreeMemory(device_.handle, memory, nullptr);
            return core::Error{"the card's memory cannot be written"};
        }
        mapped = static_cast<std::byte *>(at);
    }
    return memory;
}

core::Result<Allocation> Memory::allocate(const VkMemoryRequirements &needs, MemoryKind kind, bool for_image)
{
    const VkMemoryPropertyFlags must = must_have(kind), good = good_to_have(kind);
    std::lock_guard hold(lock_);
    std::string why = "the card has no memory of the kind needed";
    bool refused = false;
    for (const bool best : {true, false}) {             // where the best there is has run out, what will do: slower, but there
        for (std::uint32_t type = 0; type < device_.memory.memoryTypeCount; ++type) {
            const VkMemoryPropertyFlags has = device_.memory.memoryTypes[type].propertyFlags;
            if ((needs.memoryTypeBits >> type & 1u) == 0 || (has & must) != must || (has & kNotOurs) != 0 || ((has & good) == good) != best) continue;
            const core::Result<Allocation> place = take(needs, type, for_image);
            if (!place) {
                why = place.error();
                refused = true;
                continue;
            }
            if (refused && !std::exchange(told_of_refusal_, true)) core::log_warning("{}: other memory is used instead", why);
            return place;
        }
    }
    return core::Error{why};
}

core::Result<Allocation> Memory::take(const VkMemoryRequirements &needs, std::uint32_t type, bool for_image)
{
    Allocation place;
    place.size = needs.size;
    place.pool = type * 2 + (for_image ? 1 : 0);
    if (needs.size >= kOwnMemory) {
        auto memory = allocate_whole(needs.size, type, place.mapped);
        if (!memory) return core::Error{memory.error()};
        place.memory = *memory;
        used_ += needs.size;
        return place;
    }
    std::vector<Block> &pool = pools_[place.pool];
    for (std::size_t i = 0;; ++i) {
        if (i == pool.size()) {                         // where one was given back, else a new one at the end: a block's number stays
            i = static_cast<std::size_t>(std::find_if(pool.begin(), pool.end(), [](const Block &b) { return b.memory == VK_NULL_HANDLE; }) - pool.begin());
            Block block;
            auto memory = allocate_whole(kBlock, type, block.mapped);
            if (!memory) return core::Error{memory.error()};
            block.memory = *memory;
            block.places = RangeAllocator(kBlock);
            if (i == pool.size()) pool.push_back(std::move(block));
            else pool[i] = std::move(block);
        }
        if (pool[i].memory == VK_NULL_HANDLE) continue;
        const auto at = pool[i].places.take(needs.size, needs.alignment);
        if (!at) continue;
        place.memory = pool[i].memory;
        place.offset = *at;
        if (pool[i].mapped) place.mapped = pool[i].mapped + *at;
        place.block = static_cast<int>(i);
        used_ += needs.size;
        return place;
    }
}

void Memory::free(const Allocation &place)
{
    std::lock_guard hold(lock_);
    used_ -= place.size;
    if (place.block < 0) {
        vkFreeMemory(device_.handle, place.memory, nullptr);
        return;
    }
    std::vector<Block> &pool = pools_[place.pool];
    Block &block = pool[static_cast<std::size_t>(place.block)];
    block.places.give_back(place.offset, place.size);
    if (block.places.used() > 0) return;
    // One empty block is kept for what comes next; a second one goes back to the card.
    const bool other = std::any_of(pool.begin(), pool.end(), [&](const Block &b) { return &b != &block && b.memory != VK_NULL_HANDLE && b.places.used() == 0; });
    if (!other) return;
    vkFreeMemory(device_.handle, block.memory, nullptr);
    Block none;
    block = std::move(none);
}

core::Result<std::shared_ptr<render::Buffer>> Memory::buffer(std::uint64_t size, std::uint32_t use, MemoryKind kind)
{
    VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = std::max<VkDeviceSize>(size, 64);
    info.usage = usage_of_buffer(use);
    VkBuffer handle = VK_NULL_HANDLE;
    const VkResult r = vkCreateBuffer(device_.handle, &info, nullptr, &handle);
    if (r != VK_SUCCESS) return core::Error{std::string("a buffer cannot be made: ") + result_text(r)};
    VkMemoryRequirements needs;
    vkGetBufferMemoryRequirements(device_.handle, handle, &needs);
    auto place = allocate(needs, kind, false);
    if (!place) {
        vkDestroyBuffer(device_.handle, handle, nullptr);
        return core::Error{place.error()};
    }
    vkBindBufferMemory(device_.handle, handle, place->memory, place->offset);
    return std::shared_ptr<render::Buffer>(std::make_shared<Buffer>(*this, handle, *place, info.size));
}

core::Result<std::shared_ptr<render::Image>> Memory::image(const ImageInfo &wanted)
{
    VkImageCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.flags = wanted.cube ? VkImageCreateFlags{VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT} : 0;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = vk_format(wanted.format);
    info.extent = {wanted.width, wanted.height, 1};
    info.mipLevels = wanted.levels;
    info.arrayLayers = wanted.layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage_of_image(wanted);
    VkImage handle = VK_NULL_HANDLE;
    const VkResult r = vkCreateImage(device_.handle, &info, nullptr, &handle);
    if (r != VK_SUCCESS) return core::Error{std::string("a picture cannot be made: ") + result_text(r)};
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(device_.handle, handle, &needs);
    auto place = allocate(needs, MemoryKind::card, true);
    if (!place) {
        vkDestroyImage(device_.handle, handle, nullptr);
        return core::Error{place.error()};
    }
    vkBindImageMemory(device_.handle, handle, place->memory, place->offset);
    return std::shared_ptr<render::Image>(std::make_shared<Image>(*this, wanted, handle, *place));
}

} // namespace render::vulkan
