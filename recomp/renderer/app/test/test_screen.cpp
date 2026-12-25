#include <algorithm>
#include <cmath>

#include "app/controls.h"
#include "app/overlay.h"
#include "app/program_assets.h"
#include "app/test/parts.h"
#include "core/image.h"
#include "core/testing.h"

using core::testing::near;

namespace {

// Draws quads as the card will: enough to look at a line of letters.
void draw(core::Image &onto, const world::Texture &picture, const std::vector<render::Quad> &quads)
{
    int level = 0;
    for (const render::Quad &q : quads) {
        const core::Vec2 low = q.current[0].position, high = q.current[3].position, uv_low = q.current[0].uv, uv_high = q.current[3].uv;
        if (q.texture.valid()) {
            const float shrunk = (uv_high.y - uv_low.y) * static_cast<float>(picture.height) / (high.y - low.y);
            level = std::clamp(static_cast<int>(std::floor(std::log2(std::max(shrunk, 1.0f)))), 0, picture.levels - 1);
        }
        const int w = picture.level_width(level), h = picture.level_height(level);
        const std::uint8_t *pixels = &picture.rgba[picture.level_offset(level)];
        for (int y = std::max(0, static_cast<int>(low.y)); y < std::min(onto.height, static_cast<int>(std::ceil(high.y))); ++y)
            for (int x = std::max(0, static_cast<int>(low.x)); x < std::min(onto.width, static_cast<int>(std::ceil(high.x))); ++x) {
                const core::Vec2 at{(static_cast<float>(x) + 0.5f - low.x) / (high.x - low.x), (static_cast<float>(y) + 0.5f - low.y) / (high.y - low.y)};
                if (at.x < 0 || at.x >= 1 || at.y < 0 || at.y >= 1) continue;
                float alpha = 1;
                if (q.texture.valid()) {
                    const float u = core::lerp(uv_low.x, uv_high.x, at.x) * static_cast<float>(w) - 0.5f, v = core::lerp(uv_low.y, uv_high.y, at.y) * static_cast<float>(h) - 0.5f;
                    auto pixel = [&](float px, float py) {
                        const int ix = std::clamp(static_cast<int>(px), 0, w - 1), iy = std::clamp(static_cast<int>(py), 0, h - 1);
                        return static_cast<float>(pixels[static_cast<std::size_t>(iy * w + ix) * 4 + 3]) / 255;
                    };
                    const float fu = u - std::floor(u), fv = v - std::floor(v), x0 = std::floor(u), y0 = std::floor(v);
                    alpha = core::lerp(core::lerp(pixel(x0, y0), pixel(x0 + 1, y0), fu), core::lerp(pixel(x0, y0 + 1), pixel(x0 + 1, y0 + 1), fu), fv);
                }
                const core::Vec4 c = q.current[0].colour;
                alpha *= c.w;
                std::uint8_t *p = &onto.rgba[static_cast<std::size_t>(y * onto.width + x) * 4];
                const float colour[3] = {c.x, c.y, c.z};
                for (int k = 0; k < 3; ++k) p[k] = static_cast<std::uint8_t>(core::lerp(static_cast<float>(p[k]), std::min(colour[k], 1.0f) * 255, alpha) + 0.5f);
            }
    }
}

} // namespace

void test_screen()
{
    const app::ProgramAssets assets = app::make_program_assets();
    const world::Texture &picture = assets.library[assets.letters.texture];
    CHECK(assets.letters.glyphs.size() == 95 && picture.levels == 11);
    CHECK(picture.rgba.size() == picture.level_offset(picture.levels));
    for (const world::Texture &t : assets.library.textures) CHECK(t.rgba.size() == t.level_offset(t.levels));
    for (const world::Glyph &g : assets.letters.glyphs) {
        int inked = 0, at_rim = 0;                      // every sign but the space shows something and none is cut off
        const int left = static_cast<int>(std::lround(g.uv_low.x * static_cast<float>(picture.width))), top = static_cast<int>(std::lround(g.uv_low.y * static_cast<float>(picture.height)));
        for (int y = 0; y < 96; ++y)
            for (int x = 0; x < 64; ++x) {
                const bool ink = picture.rgba[static_cast<std::size_t>((top + y) * picture.width + left + x) * 4 + 3] > 0;
                inked += ink ? 1 : 0;
                at_rim += ink && (x == 0 || y == 0 || x >= 60 || y >= 92) ? 1 : 0;
            }
        CHECK((inked > 0) == (g.code != U' ') && at_rim == 0);
    }

    const app::ScreenText letters(assets.letters, world::LibraryId{3});
    CHECK(app::has_letters(assets.letters, "Ag9~ ") && !app::has_letters(assets.letters, "\xD0\x96"));
    for (const app::KeyLine &k : app::key_list()) CHECK(app::has_letters(assets.letters, k.keys) && app::has_letters(assets.letters, k.meaning));
    std::vector<render::Quad> quads;
    const float width = letters.write(quads, {10, 10}, 36, "ab c");
    CHECK(near(width, letters.width(36, "ab c")) && near(width, 2 * (9 + 9 + 5 + 9)) && quads.size() == 8);             // each with its dark edge
    CHECK(near(letters.width(36, "a\xD0\x96" "b"), 36));                                 // a sign it lacks is left out

    // The whole overlay fits into a small window and into a large one.
    app::OverlayText text;
    text.card = "NVIDIA GeForce RTX 3090   144 pictures a second   card 2.31 ms";
    text.track = "track 11 PARKLAND, the other way   weather: rain   car: MCLAREN";
    text.news = "loading car BMWZ8";
    text.help = true;
    for (const int height : {240, 480, 1080, 2160}) {
        const int across = height * 16 / 9;
        quads.clear();
        app::write_overlay(quads, letters, across, height, text);
        bool inside = true;
        std::uint64_t owner_before = 0;
        for (const render::Quad &q : quads) {
            inside = inside && q.current[0].position.x >= 0 && q.current[3].position.x <= static_cast<float>(across);
            if (height > 240) inside = inside && q.current[3].position.y <= static_cast<float>(height);
            CHECK(q.owner == owner_before + 1);
            owner_before = q.owner;
        }
        CHECK(inside);
        if (height != 1080 && height != 480) continue;
        core::Image image{across, height, {}};
        image.rgba.assign(static_cast<std::size_t>(across) * static_cast<std::size_t>(height) * 4, 120);
        draw(image, picture, quads);
        CHECK(core::write_png(std::string(TEST_OUTPUT) + "/overlay" + std::to_string(height) + ".png", image));
    }
}
