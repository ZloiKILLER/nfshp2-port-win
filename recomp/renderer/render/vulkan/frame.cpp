#include "render/vulkan/frame.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

#include "core/require.h"
#include "render/vulkan/pipelines.h"
#include "render/vulkan/swapchain.h"

namespace render::vulkan {

core::Result<std::unique_ptr<render::DrawnFrame>> DrawnFrame::create(Memory &memory, const Pipelines &pipelines, std::shared_ptr<BufferPool> pool)
{
    std::unique_ptr<DrawnFrame> f(new DrawnFrame(memory, pipelines, std::move(pool)));
    const VkDevice device = memory.device().handle;
    const VkFenceCreateInfo fence{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    const VkSemaphoreCreateInfo semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkCommandPoolCreateInfo commands{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    commands.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    commands.queueFamilyIndex = memory.device().queue_family;
    VkQueryPoolCreateInfo clock{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    clock.queryType = VK_QUERY_TYPE_TIMESTAMP;
    clock.queryCount = kMarks;
    if (vkCreateFence(device, &fence, nullptr, &f->fence_) != VK_SUCCESS || vkCreateSemaphore(device, &semaphore, nullptr, &f->acquired) != VK_SUCCESS ||
        vkCreateCommandPool(device, &commands, nullptr, &f->commands_) != VK_SUCCESS || vkCreateQueryPool(device, &clock, nullptr, &f->clock_) != VK_SUCCESS)
        return core::Error{"no commands for a picture"};
    VkCommandBufferAllocateInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool = f->commands_;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device, &info, &f->buffer_) != VK_SUCCESS) return core::Error{"no commands for a picture"};
    auto counted = memory.buffer(256, BufferUse::storage, MemoryKind::read_back);
    if (!counted) return core::Error{counted.error()};
    f->counted_ = *counted;
    std::ranges::fill(f->counted_->mapped(), std::byte{0});
    return std::unique_ptr<render::DrawnFrame>(std::move(f));
}

DrawnFrame::~DrawnFrame()
{
    const VkDevice device = device_.handle;
    for (VkDescriptorPool p : sets_) vkDestroyDescriptorPool(device, p, nullptr);
    if (clock_) vkDestroyQueryPool(device, clock_, nullptr);
    if (commands_) vkDestroyCommandPool(device, commands_, nullptr);
    if (acquired) vkDestroySemaphore(device, acquired, nullptr);
    if (fence_) vkDestroyFence(device, fence_, nullptr);
}

Answer DrawnFrame::wait()
{
    if (!pending_) return Answer::fine;
    if (const Answer a = answer_of(vkWaitForFences(device_.handle, 1, &fence_, VK_TRUE, ~std::uint64_t{0}), "waiting for the card"); a != Answer::fine) return a;
    pending_ = false;
    kept_.clear();
    times_.clear();
    began_ms_ = ended_ms_ = 0;
    if (marks_.size() > 1 && device_.timestamp_ns > 0) {
        std::array<std::uint64_t, kMarks> at{};
        if (vkGetQueryPoolResults(device_.handle, clock_, 0, static_cast<std::uint32_t>(marks_.size()), sizeof at, at.data(), sizeof at[0],
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            for (std::size_t i = 1; i < marks_.size(); ++i) {
                const std::uint64_t took = (at[i] - at[i - 1]) & device_.timestamp_mask;
                add_time(marks_[i], static_cast<double>(took) * device_.timestamp_ns * 1e-6);
            }
            first_mark_ = at[0];
            began_ms_ = static_cast<double>(at[0] & device_.timestamp_mask) * device_.timestamp_ns * 1e-6;
            ended_ms_ = static_cast<double>(at[marks_.size() - 1] & device_.timestamp_mask) * device_.timestamp_ns * 1e-6;
        }
    }
    std::memcpy(&told_, counted_->mapped().data(), sizeof told_);
    std::ranges::fill(counted_->mapped(), std::byte{0});
    return Answer::fine;
}

render::Commands &DrawnFrame::begin()
{
    vkResetFences(device_.handle, 1, &fence_);
    vkResetCommandPool(device_.handle, commands_, 0);
    for (std::size_t i = 0; i < sets_.size() && i <= open_sets_; ++i) vkResetDescriptorPool(device_.handle, sets_[i], 0);
    open_sets_ = 0;
    memory.clear();
    marks_.clear();
    VkCommandBufferBeginInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(buffer_, &info);
    vkCmdResetQueryPool(buffer_, clock_, 0, kMarks);
    recorded_.start(buffer_);
    return recorded_;
}

Answer DrawnFrame::submit(Window *shown_in)
{
    const VkSemaphore wait_for = shown_in ? acquired : VK_NULL_HANDLE, then = shown_in ? static_cast<Swapchain &>(*shown_in).drawn() : VK_NULL_HANDLE;
    recorded_.flush();
    vkEndCommandBuffer(buffer_);
    VkCommandBufferSubmitInfo commands{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    commands.commandBuffer = buffer_;
    VkSemaphoreSubmitInfo before{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    before.semaphore = wait_for;
    before.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo after{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    after.semaphore = then;
    after.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 info{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    info.waitSemaphoreInfoCount = wait_for ? 1 : 0;
    info.pWaitSemaphoreInfos = &before;
    info.commandBufferInfoCount = 1;
    info.pCommandBufferInfos = &commands;
    info.signalSemaphoreInfoCount = then ? 1 : 0;
    info.pSignalSemaphoreInfos = &after;
    const VkResult r = device_.submit(info, fence_);
    pending_ = r == VK_SUCCESS;
    return answer_of(r, "sending a picture to the card");
}

Set DrawnFrame::set(SetKind kind, std::span<const Bound> entries)
{
    const VkDescriptorSetLayout layout = pipelines_.set_layout_of(kind);
    VkDescriptorSet out = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    for (;; ++open_sets_) {
        if (open_sets_ == sets_.size()) {
            constexpr std::uint32_t kSets = 128;
            const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSets * 6},
                                                  {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSets},
                                                  {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets * 4},
                                                  {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets}};
            VkDescriptorPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            pool.maxSets = kSets;
            pool.poolSizeCount = 4;
            pool.pPoolSizes = sizes;
            VkDescriptorPool made = VK_NULL_HANDLE;
            core::require(vkCreateDescriptorPool(device_.handle, &pool, nullptr, &made) == VK_SUCCESS, "no room for descriptor sets");
            sets_.push_back(made);
        }
        info.descriptorPool = sets_[open_sets_];
        const VkResult r = vkAllocateDescriptorSets(device_.handle, &info, &out);
        if (r == VK_SUCCESS) break;
        core::require(r == VK_ERROR_OUT_OF_POOL_MEMORY || r == VK_ERROR_FRAGMENTED_POOL, "a descriptor set cannot be made");
    }
    std::array<VkWriteDescriptorSet, 16> writes{};
    std::array<VkDescriptorBufferInfo, 16> buffers{};
    std::array<VkDescriptorImageInfo, 16> images{};
    core::require(entries.size() <= writes.size(), "a descriptor set with more than 16 entries");
    std::uint32_t count = 0;
    for (const Bound &b : entries) {
        VkDescriptorBufferInfo &buffer = buffers[count];
        VkDescriptorImageInfo &image = images[count];
        VkWriteDescriptorSet &w = writes[count++];
        w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = out;
        w.dstBinding = b.binding;
        w.descriptorCount = 1;
        w.pBufferInfo = &buffer;
        w.pImageInfo = &image;
        if (b.buffer) buffer = {handle_of(b.buffer), b.at, b.bytes == Bound::kAll ? VK_WHOLE_SIZE : b.bytes};
        if (b.image) {
            Image &i = own(*b.image);
            image.imageView = b.level == Bound::kWhole ? i.view() : i.view_of(b.level, b.layer);
            image.imageLayout = b.kind == Bound::Kind::stored ? VK_IMAGE_LAYOUT_GENERAL : i.read_layout();
            image.sampler = b.kind == Bound::Kind::sampled ? pipelines_.sampler(b.filter) : VK_NULL_HANDLE;
        }
        switch (b.kind) {
        case Bound::Kind::storage: w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; break;
        case Bound::Kind::uniform: w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; break;
        case Bound::Kind::sampled: w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; break;
        case Bound::Kind::stored: w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; break;
        }
    }
    vkUpdateDescriptorSets(device_.handle, count, writes.data(), 0, nullptr);
    return {kind, reinterpret_cast<std::uint64_t>(out)};
}

void DrawnFrame::mark(const char *name)
{
    if (marks_.size() >= kMarks || device_.timestamp_ns <= 0) return;
    vkCmdWriteTimestamp2(buffer_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, clock_, static_cast<std::uint32_t>(marks_.size()));
    marks_.push_back(name);
}

// The marks the card has made can still be read when it is gone, if the driver gives them then.
std::string DrawnFrame::last_seen() const
{
    if (!pending_) return {};
    struct Mark {
        std::uint64_t at = 0, made = ~std::uint64_t{0};
    };
    std::array<Mark, kMarks> all{};
    const std::uint32_t count = static_cast<std::uint32_t>(marks_.size());
    if (count > 0) vkGetQueryPoolResults(device_.handle, clock_, 0, count, sizeof all, all.data(), sizeof(Mark), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (all[0].made == ~std::uint64_t{0}) return "how far it had come the driver does not tell";
    if (all[0].made != 0 && all[0].at == first_mark_) return "not begun";                // the marks are still those of the picture before
    for (std::uint32_t i = 0; i < count; ++i)
        if (all[i].made == 0) return i == 0 ? "before its first pass" : std::format("in the pass \"{}\", {} of {}", marks_[i], i, count - 1);
    return "past its last pass";
}

} // namespace render::vulkan
