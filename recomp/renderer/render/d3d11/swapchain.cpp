#include "render/d3d11/swapchain.h"

#include <algorithm>

#include "core/log.h"

namespace render::d3d11 {
namespace {
constexpr UINT kPictures = 3, kAhead = 2;               // the window's; how many may wait to be shown
}

// 8 bits a channel for what stays within white; past it scRGB, if the screen the window is on is in HDR.
WindowFormats window_formats(const Device &device)
{
    WindowFormats out;
    if (!device.window) return out;
    const HMONITOR here = MonitorFromWindow(device.window, MONITOR_DEFAULTTONEAREST);
    ComPtr<IDXGIFactory1> factory;                      // a new one: it knows of the screens as they are now
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return out;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf()) == S_OK; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf()) == S_OK; ++o) {
            ComPtr<IDXGIOutput6> newer;
            DXGI_OUTPUT_DESC1 desc{};
            if (FAILED(output.As(&newer)) || FAILED(newer->GetDesc1(&desc)) || desc.Monitor != here) continue;
            if (desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) out.bright = Format::rgba16f;
        }
    }
    return out;
}

Swapchain::~Swapchain()
{
    device_.wait_idle();
    if (free_) CloseHandle(free_);
}

void Swapchain::ask(int width, int height, bool vsync)
{
    asked_for_none_ = width <= 0 || height <= 0;        // else as large as the window is
    vsync_ = vsync;
}

void Swapchain::show_past_white(bool past)
{
    if (past == past_white_) return;
    past_white_ = past;
    stale_ = true;
}

HRESULT Swapchain::create(Extent size, DXGI_FORMAT format)
{
    BOOL tears = FALSE;
    ComPtr<IDXGIFactory5> newer;
    if (SUCCEEDED(device_.factory.As(&newer)) && FAILED(newer->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tears, sizeof tears))) tears = FALSE;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = size.width;
    desc.Height = size.height;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.Scaling = DXGI_SCALING_STRETCH;
    HRESULT r = E_FAIL;
    // Windows 10; Windows 8; what there was before
    for (const DXGI_SWAP_EFFECT effect : {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_SWAP_EFFECT_DISCARD}) {
        const bool flips = effect != DXGI_SWAP_EFFECT_DISCARD;
        desc.SwapEffect = effect;
        desc.BufferCount = flips ? kPictures : 1;
        desc.Flags = flags_ = flips ? static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) | (tears ? static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0u) : 0u;
        r = device_.factory->CreateSwapChainForHwnd(device_.device.Get(), device_.window, &desc, nullptr, nullptr, &handle_);
        if (SUCCEEDED(r)) break;
    }
    if (FAILED(r)) return r;
    device_.factory->MakeWindowAssociation(device_.window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);             // the window is the program's
    ComPtr<IDXGISwapChain2> waits;
    if (flags_ != 0 && SUCCEEDED(handle_.As(&waits)) && SUCCEEDED(waits->SetMaximumFrameLatency(kAhead))) free_ = waits->GetFrameLatencyWaitableObject();
    return S_OK;
}

HRESULT Swapchain::make(Extent size)
{
    const Format format = past_white_ ? formats_.bright : formats_.plain;
    HRESULT r = S_OK;
    if (!handle_) {
        r = create(size, dxgi_format(format));
    } else {
        image_.reset();
        device_.context->ClearState();
        device_.context->Flush();
        r = handle_->ResizeBuffers(0, size.width, size.height, dxgi_format(format), flags_);
    }
    if (FAILED(r)) return r;
    if (ComPtr<IDXGISwapChain3> colors; SUCCEEDED(handle_.As(&colors)))
        r = colors->SetColorSpace1(past_white_ ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    if (FAILED(r)) core::log_warning("the window's colours: {}", result_text(r));
    ComPtr<ID3D11Texture2D> picture;
    if (r = handle_->GetBuffer(0, IID_PPV_ARGS(&picture)); FAILED(r)) return r;
    image_ = memory_.around({.format = format, .width = size.width, .height = size.height, .use = ImageUse::drawn_into}, std::move(picture));
    made_ = size;
    stale_ = false;
    core::log_info("the window's pictures: {} x {}{}{}", size.width, size.height, past_white_ ? ", past white" : "", (flags_ & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0 ? ", shown at once if asked" : "");
    return S_OK;
}

render::Image *Swapchain::acquire(render::DrawnFrame &, Answer &answer)
{
    answer = Answer::fine;
    RECT area{};
    if (asked_for_none_ || !GetClientRect(device_.window, &area) || area.right <= 0 || area.bottom <= 0) return nullptr;       // minimised
    const Extent size{static_cast<std::uint32_t>(area.right), static_cast<std::uint32_t>(area.bottom)};
    if (stale_ || !handle_ || !image_ || size != made_) {
        answer = device_.answer_of(make(size), "the window's pictures");
        if (answer != Answer::fine) return nullptr;
    }
    if (free_ && !waited_) {
        WaitForSingleObjectEx(free_, 1000, FALSE);
        waited_ = true;
    }
    return image_.get();
}

Answer Swapchain::present()
{
    waited_ = false;
    const HRESULT r = handle_->Present(vsync_ ? 1 : 0, !vsync_ && (flags_ & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0 ? DXGI_PRESENT_ALLOW_TEARING : 0);
    return device_.answer_of(r, "showing a picture");
}

} // namespace render::d3d11
