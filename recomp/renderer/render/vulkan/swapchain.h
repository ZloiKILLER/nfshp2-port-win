// The window's pictures.
#pragma once
#include <memory>
#include <vector>

#include "render/card/window.h"
#include "render/vulkan/device.h"
#include "render/vulkan/memory.h"

namespace render::vulkan {

WindowFormats window_formats(const Device &device);

class Swapchain final : public Window {
public:
    Swapchain(Device &device, Memory &memory, const WindowFormats &formats) : device_(device), memory_(memory), formats_(formats) {}
    ~Swapchain() override;

    void ask(int width, int height, bool vsync) override;
    void show_past_white(bool past) override;
    void can_show(const WindowFormats &formats) override { formats_ = formats; }
    render::Image *acquire(render::DrawnFrame &frame, Answer &answer) override;
    VkSemaphore drawn() const { return drawn_[index_]; }                    // to be signalled when it is finished
    Answer present() override;

private:
    VkResult make();
    void drop();
    render::Image *acquire(VkSemaphore done, VkResult &result);

    Device &device_;
    Memory &memory_;
    WindowFormats formats_;
    bool past_white_ = false;
    VkSwapchainKHR handle_ = VK_NULL_HANDLE;
    std::vector<std::unique_ptr<Image>> images_;
    std::vector<VkSemaphore> drawn_;
    std::uint32_t index_ = 0;
    int width_ = 0, height_ = 0;
    bool vsync_ = true, stale_ = true;
};

} // namespace render::vulkan
