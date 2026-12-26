// Pictures into a window that is never shown.
#include "test_pictures.h"

#ifdef _WIN32
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "core/log.h"
#include "core/testing.h"
#include "render/renderer.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {

class HiddenWindow {
public:
    HiddenWindow()
    {
        WNDCLASSW c{};
        c.lpfnWndProc = DefWindowProcW;
        c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"speed2 test";
        RegisterClassW(&c);
        window_ = CreateWindowExW(0, c.lpszClassName, L"", WS_POPUP, 0, 0, 320, 200, nullptr, nullptr, c.hInstance, nullptr);
    }
    ~HiddenWindow() { DestroyWindow(window_); }
    HiddenWindow(const HiddenWindow &) = delete;
    HiddenWindow &operator=(const HiddenWindow &) = delete;

    void size(int width, int height) { SetWindowPos(window_, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
    core::NativeWindow native() const { return {core::WindowSystem::windows, GetModuleHandleW(nullptr), window_}; }

private:
    HWND window_ = nullptr;
};

void draw_into(HiddenWindow &window, render::CardApi api, const render::DeviceInfo &card)
{
    window.size(320, 200);
    render::RendererSetup setup;
    setup.api = api;
    setup.gpu = card.name;
    setup.window = window.native();
    setup.width = 320, setup.height = 200;
    setup.checks = true;
    const auto made = render::Renderer::create(setup);
    CHECK(made.ok());
    if (!made.ok()) {
        core::log_error("{}", made.error());
        return;
    }
    render::Renderer &r = **made;
    CHECK(r.submit({}).ok());
    const auto draw = [&](render::DrawResult wanted) {
        for (int i = 0; i < 4; ++i) CHECK(r.draw(1) == wanted);
    };
    draw(render::DrawResult::drawn);
    for (const int width : {500, 200}) {                // larger, smaller
        window.size(width, 300);
        r.resize(width, 300);
        draw(render::DrawResult::drawn);
        const auto picture = r.read_picture();
        CHECK(picture.ok() && picture->width == width && picture->height == 300);
    }
    r.resize(0, 0);                                     // minimised
    draw(render::DrawResult::skipped);
    r.resize(200, 300);
    draw(render::DrawResult::drawn);
    render::RenderSettings settings;
    // HDR, whether the screen has it now or not: it is asked for again and again, and the picture goes on
    settings.hdr = true;
    double first = 0, longest = 0;                      // of the later ones
    for (int i = 0; i < 5; ++i) {
        const auto start = std::chrono::steady_clock::now();
        r.set_settings(settings);
        const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (i == 0) first = took;
        else longest = std::max(longest, took);
        draw(render::DrawResult::drawn);
    }
    std::printf("%s, %s: the window is asked for HDR in %.2f ms, later in at most %.2f\n", card.name.c_str(), api == render::CardApi::direct3d11 ? "Direct3D 11" : "Vulkan", first, longest);
    settings.hdr = false;
    r.set_settings(settings);
    draw(render::DrawResult::drawn);
    settings.vsync = !settings.vsync;
    settings.antialiasing = render::Antialiasing::taa;
    r.set_settings(settings);
    draw(render::DrawResult::drawn);
    // one picture late by 40 ms: the card had nothing of ours to do before it, and what it waited for is told. Its times come two later.
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    for (int i = 0; i < 3; ++i) CHECK(r.draw(1) == render::DrawResult::drawn);
    const render::FrameTimes &t = r.times();
    std::printf("%s, %s: a picture 40 ms late: the card free %.2f before it; processor %.2f, waited %.2f for the card, %.2f for the window, shown in %.2f\n", card.name.c_str(),
                api == render::CardApi::direct3d11 ? "Direct3D 11" : "Vulkan", t.gpu_free_ms, t.cpu_ms, t.card_wait_ms, t.window_wait_ms, t.show_ms);
    CHECK(t.gpu_free_ms > 30 && t.gpu_free_ms < 200);
    CHECK(t.show_ms > 0 && t.card_wait_ms >= 0 && t.window_wait_ms > 0 && t.card_wait_ms + t.window_wait_ms <= t.cpu_ms);
}

} // namespace

// The ways one after the other into the same window, as when the first does not start and the other takes its place.
void test_window(const char *only)
{
    HiddenWindow window;
    const int errors = core::logged_errors();
    for (const render::CardApi api : {render::CardApi::vulkan, render::CardApi::direct3d11}) {
        if (only && (std::string(only) == "vulkan") != (api == render::CardApi::vulkan)) continue;
        const auto cards = render::list_devices(api);
        if (!cards) continue;
        for (const render::DeviceInfo &card : *cards)
            if (card.lacks.empty()) draw_into(window, api, card);
    }
    CHECK(core::logged_errors() == errors);
}
#else
void test_window(const char *) {}
#endif
