#include "app/program_assets.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "app/plain_letters.h"
#include "app/small_levels.h"

namespace app {
namespace {

template <class Alpha>                                  // of x and y, -1..1
world::Texture white_shape(const char *name, int width, int height, Alpha &&alpha)
{
    world::Texture t;
    t.name = name;
    t.width = width;
    t.height = height;
    t.alpha = world::AlphaKind::smooth;
    t.wrap_u = t.wrap_v = world::Wrap::clamp;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float at_x = (static_cast<float>(x) + 0.5f) / static_cast<float>(width) * 2 - 1, at_y = (static_cast<float>(y) + 0.5f) / static_cast<float>(height) * 2 - 1;
            const auto a = static_cast<std::uint8_t>(std::clamp(alpha(at_x, at_y), 0.0f, 1.0f) * 255 + 0.5f);
            t.rgba.insert(t.rgba.end(), {255, 255, 255, a});
        }
    add_small_levels(t);
    return t;
}

float fall(float from_middle) { return std::max(0.0f, 1 - from_middle * from_middle); }

} // namespace

ProgramAssets make_program_assets()
{
    ProgramAssets out;
    PlainLetters letters = make_plain_letters();
    out.library.name = "program";
    out.letters = std::move(letters.font);
    out.letters.texture = world::TextureId{0};
    out.flake = world::TextureId{1};
    out.drop = world::TextureId{2};
    out.library.textures.push_back(std::move(letters.picture));
    out.library.textures.push_back(white_shape("FLAKE", 32, 32, [](float x, float y) { return fall(std::hypot(x, y)); }));
    out.library.textures.push_back(white_shape("DROP", 8, 64, [](float x, float y) { return fall(x) * fall(y); }));
    return out;
}

} // namespace app
