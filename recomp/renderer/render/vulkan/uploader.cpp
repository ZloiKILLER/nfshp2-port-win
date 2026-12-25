#include "render/vulkan/uploader.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace render::vulkan {
namespace {
constexpr VkDeviceSize kLittle = VkDeviceSize{1} << 20, kMuch = VkDeviceSize{16} << 20;      // a staging buffer: the first one, the next ones
constexpr VkDeviceSize kMostStaged = VkDeviceSize{64} << 20;                                // under way at once
}

// ---- copies on their way ----

Copies::~Copies()
{
    std::lock_guard hold(lock_);
    for (Lot &lot : sent_) vkWaitForFences(device_.handle, 1, &lot.fence, VK_TRUE, ~std::uint64_t{0});
    for (Lot &lot : sent_) destroy(lot);
    for (Lot &lot : given_) destroy(lot);
    for (Lot &lot : idle_) destroy(lot);
}

void Copies::destroy(Lot &lot)
{
    if (lot.fence) vkDestroyFence(device_.handle, lot.fence, nullptr);
    if (lot.pool) vkDestroyCommandPool(device_.handle, lot.pool, nullptr);
    lot = {};
}

// Its commands may be used again. What it kept goes to `done`, to be let go without the lock.
void Copies::put_by(Lot &lot, std::vector<std::shared_ptr<const void>> &done)
{
    done.insert(done.end(), std::make_move_iterator(lot.kept.begin()), std::make_move_iterator(lot.kept.end()));
    lot.kept.clear();
    lot.staged = 0;
    vkResetFences(device_.handle, 1, &lot.fence);
    vkResetCommandPool(device_.handle, lot.pool, 0);
    idle_.push_back(std::move(lot));
}

bool Copies::much_under_way()
{
    std::lock_guard hold(lock_);
    return staged_ > kMostStaged;
}

core::Result<Copies::Lot> Copies::lot()
{
    std::vector<std::shared_ptr<const void>> done;      // goes after the lock does
    if (much_under_way()) send_all();
    std::lock_guard hold(lock_);
    while (!sent_.empty()) {
        Lot &first = sent_.front();
        const VkResult r = staged_ > kMostStaged ? vkWaitForFences(device_.handle, 1, &first.fence, VK_TRUE, ~std::uint64_t{0}) : vkGetFenceStatus(device_.handle, first.fence);
        if (r == VK_NOT_READY || r == VK_TIMEOUT) break;                // any error: the card is gone and with it the work
        staged_ -= first.staged;
        put_by(first, done);
        sent_.pop_front();
    }
    if (!idle_.empty()) {
        Lot out = std::move(idle_.back());
        idle_.pop_back();
        return out;
    }
    Lot out;
    VkCommandPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = device_.queue_family;
    if (vkCreateCommandPool(device_.handle, &pool, nullptr, &out.pool) != VK_SUCCESS) return core::Error{"no command pool for loading"};
    VkCommandBufferAllocateInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool = out.pool;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    const VkFenceCreateInfo fence{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkAllocateCommandBuffers(device_.handle, &info, &out.commands) != VK_SUCCESS || vkCreateFence(device_.handle, &fence, nullptr, &out.fence) != VK_SUCCESS) {
        destroy(out);
        return core::Error{"no commands for loading"};
    }
    return out;
}

void Copies::give(Lot &&recorded)
{
    std::lock_guard hold(lock_);
    staged_ += recorded.staged;
    given_.push_back(std::move(recorded));
}

void Copies::drop(Lot &&unfinished)
{
    std::vector<std::shared_ptr<const void>> done;
    std::lock_guard hold(lock_);
    put_by(unfinished, done);
}

std::unique_ptr<render::Uploader> Copies::uploader() { return std::make_unique<Uploader>(memory_, *this); }

// One sender at a time, for their order's sake; the driver takes its time, and whoever gives something meanwhile does not wait for it.
VkResult Copies::send_all()
{
    std::lock_guard one(sending_);
    for (;;) {
        Lot first;
        {
            std::lock_guard hold(lock_);
            if (given_.empty()) return VK_SUCCESS;
            first = std::move(given_.front());
            given_.pop_front();
        }
        VkCommandBufferSubmitInfo buffer{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        buffer.commandBuffer = first.commands;
        VkSubmitInfo2 submission{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submission.commandBufferInfoCount = 1;
        submission.pCommandBufferInfos = &buffer;
        const VkResult r = device_.submit(submission, first.fence);
        std::lock_guard hold(lock_);
        if (r != VK_SUCCESS) {
            given_.push_front(std::move(first));
            return r;
        }
        sent_.push_back(std::move(first));
    }
}

Answer Copies::send() { return answer_of(send_all(), "sending new things to the card"); }

Answer Copies::wait()
{
    VkResult r = send_all();
    std::lock_guard hold(lock_);
    for (Lot &lot : sent_)
        if (r == VK_SUCCESS) r = vkWaitForFences(device_.handle, 1, &lot.fence, VK_TRUE, ~std::uint64_t{0});
    return answer_of(r, "loading to the card");
}

// ---- one lot of them ----

Uploader::~Uploader()
{
    if (!open_) return;
    vkEndCommandBuffer(lot_.commands);
    copies_.drop(std::move(lot_));
}

void Uploader::begin()
{
    if (open_ || !error_.empty()) return;
    auto lot = copies_.lot();
    if (!lot) {
        error_ = lot.error();
        return;
    }
    lot_ = std::move(*lot);
    VkCommandBufferBeginInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(lot_.commands, &info);
    everything_before_this();           // pictures being drawn still read other parts of the same buffers
    open_ = true;
}

void Uploader::everything_before_this()
{
    VkMemoryBarrier2 all{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    all.srcStageMask = all.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    all.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    all.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo info{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &all;
    vkCmdPipelineBarrier2(lot_.commands, &info);
}

void Uploader::hand_over()
{
    if (!open_) return;
    vkEndCommandBuffer(lot_.commands);
    lot_.kept.insert(lot_.kept.end(), images_.begin(), images_.end());
    lot_.kept.insert(lot_.kept.end(), kept_.begin(), kept_.end());
    copies_.give(std::move(lot_));
    lot_ = {};
    staging_.reset();
    filled_ = 0;
    open_ = false;
}

Uploader::Staged Uploader::stage(VkDeviceSize size)
{
    constexpr VkDeviceSize kAlign = 16;
    if (staging_ && filled_ + size > staging_->size()) hand_over(), much_ = true;
    begin();
    if (!error_.empty()) return {};
    if (!staging_) {
        auto made = memory_.buffer(std::max(size, much_ ? kMuch : kLittle), BufferUse::copied_from, MemoryKind::staging);
        if (!made) {
            error_ = made.error();
            return {};
        }
        staging_ = *made;
        lot_.kept.push_back(staging_);
        lot_.staged += staging_->size();
    }
    const Staged out{filled_, staging_->mapped().subspan(static_cast<std::size_t>(filled_), static_cast<std::size_t>(size))};
    filled_ = (filled_ + size + kAlign - 1) / kAlign * kAlign;
    return out;
}

void Uploader::keep(const std::shared_ptr<render::Buffer> &buffer)
{
    if (std::find(kept_.begin(), kept_.end(), buffer) == kept_.end()) kept_.push_back(buffer);
}

void Uploader::to_buffer(const std::shared_ptr<render::Buffer> &to, std::uint64_t at, std::span<const std::byte> bytes)
{
    keep(to);
    while (!bytes.empty()) {
        const std::size_t size = std::min<std::size_t>(bytes.size(), static_cast<std::size_t>(kMuch));
        const Staged room = stage(size);
        if (room.bytes.empty()) return;
        std::memcpy(room.bytes.data(), bytes.data(), size);
        const VkBufferCopy region{room.at, at, size};
        vkCmdCopyBuffer(lot_.commands, handle_of(*staging_), handle_of(*to), 1, &region);
        at += size;
        bytes = bytes.subspan(size);
    }
}

void Uploader::begin_image(const std::shared_ptr<render::Image> &image)
{
    if (std::find(images_.begin(), images_.end(), image) != images_.end()) return;
    images_.push_back(image);
    VkImageMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = own(*image).handle();
    b.subresourceRange = {own(*image).aspect(), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    VkDependencyInfo info{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.imageMemoryBarrierCount = 1;
    info.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(lot_.commands, &info);
}

void Uploader::to_image(const std::shared_ptr<render::Image> &to, std::uint32_t level, std::span<const std::byte> bytes)
{
    const Staged room = stage(bytes.size());
    if (room.bytes.empty()) return;
    std::memcpy(room.bytes.data(), bytes.data(), bytes.size());
    begin_image(to);
    VkBufferImageCopy region{};
    region.bufferOffset = room.at;
    region.imageSubresource = {own(*to).aspect(), level, 0, 1};
    region.imageExtent = {std::max(to->info().width >> level, 1u), std::max(to->info().height >> level, 1u), 1};
    vkCmdCopyBufferToImage(lot_.commands, handle_of(*staging_), own(*to).handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void Uploader::copy(const std::shared_ptr<render::Buffer> &from, std::uint64_t from_at, const std::shared_ptr<render::Buffer> &to, std::uint64_t to_at, std::uint64_t size)
{
    if (size == 0) return;
    keep(from);
    keep(to);
    begin();
    if (!open_) return;
    const VkBufferCopy region{from_at, to_at, size};
    everything_before_this();           // `from` may have been filled a moment ago
    vkCmdCopyBuffer(lot_.commands, handle_of(*from), handle_of(*to), 1, &region);
    everything_before_this();           // and what is written next may fall on the same bytes of `to`
}

core::Result<bool> Uploader::finish()
{
    if (open_) {
        std::vector<VkImageMemoryBarrier2> barriers;
        for (const std::shared_ptr<render::Image> &image : images_) {
            VkImageMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = own(*image).handle();
            b.subresourceRange = {own(*image).aspect(), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            barriers.push_back(b);
            own(*image).state = {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
        }
        everything_before_this();
        VkDependencyInfo info{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size());
        info.pImageMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(lot_.commands, &info);
        hand_over();
    }
    images_.clear();
    kept_.clear();
    if (!error_.empty()) return core::Error{error_};
    return true;
}

} // namespace render::vulkan
