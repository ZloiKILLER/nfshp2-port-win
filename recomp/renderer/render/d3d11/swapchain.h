// The window's pictures as DXGI has them.
#pragma once
#include <memory>

#include "render/card/window.h"
#include "render/d3d11/memory.h"

namespace render::d3d11 {

WindowFormats window_formats(const Device &device);

class Swapchain final : public Window {
public:
    Swapchain(Memory &memory, const WindowFormats &formats) : memory_(memory), device_(memory.device()), formats_(formats) {}
    ~Swapchain() override;

    void ask(int width, int height, bool vsync) override;
    void show_past_white(bool past) override;
    void can_show(const WindowFormats &formats) override { formats_ = formats; }
    render::Image *acquire(render::DrawnFrame &frame, Answer &answer) override;
    Answer present() override;

private:
    HRESULT make(Extent size);
    HRESULT create(Extent size, DXGI_FORMAT format);

    Memory &memory_;
    Device &device_;
    WindowFormats formats_;
    ComPtr<IDXGISwapChain1> handle_;
    std::shared_ptr<render::Image> image_;
    HANDLE free_ = nullptr;             // signalled when the window can take another picture
    UINT flags_ = 0;
    Extent made_;
    bool asked_for_none_ = true, vsync_ = true, past_white_ = false, stale_ = true, waited_ = false;
};

} // namespace render::d3d11
