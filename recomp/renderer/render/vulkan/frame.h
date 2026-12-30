// The commands of one picture and what goes with them: descriptor sets, the card's clock, the fence that says it is done.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "render/card/frame.h"
#include "render/vulkan/commands.h"
#include "render/vulkan/memory.h"

namespace render::vulkan {

class DrawnFrame final : public render::DrawnFrame {
public:
    static core::Result<std::unique_ptr<render::DrawnFrame>> create(Memory &memory, const Pipelines &pipelines, std::shared_ptr<BufferPool> pool);
    ~DrawnFrame() override;

    Answer wait() override;
    render::Commands &begin() override;
    Answer submit(Window *shown_in) override;
    using render::DrawnFrame::set;
    Set set(SetKind kind, std::span<const Bound> entries) override;
    void mark(const char *name) override;
    const render::Buffer &counted() const override { return *counted_; }
    std::string last_seen() const override;

    VkSemaphore acquired = VK_NULL_HANDLE;              // the window's picture is there to be drawn into

private:
    DrawnFrame(Memory &m, const Pipelines &pipelines, std::shared_ptr<BufferPool> pool)
        : render::DrawnFrame(std::move(pool)), device_(m.device()), pipelines_(pipelines), recorded_(pipelines) {}
    static constexpr std::uint32_t kMarks = 64;
    Device &device_;
    const Pipelines &pipelines_;
    Commands recorded_;
    VkCommandPool commands_ = VK_NULL_HANDLE;
    VkCommandBuffer buffer_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    bool pending_ = false;
    std::shared_ptr<render::Buffer> counted_;
    std::vector<VkDescriptorPool> sets_;
    std::size_t open_sets_ = 0;
    VkQueryPool clock_ = VK_NULL_HANDLE;
    std::vector<const char *> marks_;
    std::uint64_t first_mark_ = 0;      // by the card's clock, of the picture before in this place
};

} // namespace render::vulkan
