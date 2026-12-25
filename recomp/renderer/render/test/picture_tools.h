// What the tests of pictures share: a card's pictures read back, two of them compared, one written to a file for a look.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "core/image.h"
#include "core/testing.h"
#include "generated_scene.h"
#include "render/renderer.h"

inline constexpr int kWidth = 1280, kHeight = 720;

struct Difference {
    int most = 0;                       // of one channel
    std::size_t pixels = 0;             // with more than `slight`
};
inline Difference compare(const core::Image &a, const core::Image &b, int slight = 1)
{
    Difference d;
    if (a.rgba.size() != b.rgba.size()) return {255, a.rgba.size()};
    for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
        int most = 0;
        for (std::size_t c = 0; c < 3; ++c) most = std::max(most, std::abs(int{a.rgba[i + c]} - int{b.rgba[i + c]}));
        d.most = std::max(d.most, most);
        if (most > slight) ++d.pixels;
    }
    return d;
}

inline core::Vec3 colour_at(const core::Image &p, int x, int y)
{
    const std::size_t i = static_cast<std::size_t>(y * p.width + x) * 4;
    return {static_cast<float>(p.rgba[i]), static_cast<float>(p.rgba[i + 1]), static_cast<float>(p.rgba[i + 2])};
}

struct CardOf : render::DeviceInfo {     // a card, and how it is talked to
    render::CardApi api = render::CardApi::vulkan;
    std::string called() const { return name + (api == render::CardApi::direct3d11 ? ", Direct3D 11" : ", Vulkan"); }
};

inline std::string file_of(const std::string &picture, bool integrated, render::CardApi api)
{
    return std::string(TEST_OUTPUT) + "/" + picture + (integrated ? "_integrated" : "_own") + (api == render::CardApi::direct3d11 ? "_d3d11" : "") + ".png";
}
inline std::vector<std::string> g_pictures;             // every one drawn

class Card {
public:
    explicit Card(const CardOf &info) : integrated_(info.integrated), api_(info.api) {}

    core::Image picture(render::Renderer &r, const char *name, int warm_up = 3)
    {
        for (int i = 0; i < warm_up; ++i) CHECK(r.draw(1) == render::DrawResult::drawn);
        auto p = r.read_picture();
        CHECK(p.ok());
        if (!p) return {};
        if (name) CHECK(core::write_png(file_of(name, integrated_, api_), *p));
        if (name && std::ranges::find(g_pictures, name) == g_pictures.end()) g_pictures.push_back(name);
        return std::move(*p);
    }

private:
    bool integrated_;
    render::CardApi api_;
};
