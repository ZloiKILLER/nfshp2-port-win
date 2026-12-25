#include "app/screen_text.h"

#include <algorithm>
#include <cmath>

namespace app {
namespace {

// The next sign of a UTF-8 text; what is no UTF-8 is a question mark.
char32_t next_sign(std::string_view &text)
{
    const auto first = static_cast<unsigned char>(text.front());
    const std::size_t length = first < 0x80 ? 1 : (first >> 5) == 6 ? 2 : (first >> 4) == 14 ? 3 : (first >> 3) == 30 ? 4 : 0;
    if (length == 0 || length > text.size()) {
        text.remove_prefix(1);
        return U'?';
    }
    char32_t code = length == 1 ? first : first & (0x7Fu >> length);
    for (std::size_t i = 1; i < length; ++i) code = code << 6 | (static_cast<unsigned char>(text[i]) & 0x3Fu);
    text.remove_prefix(length);
    return code;
}

const world::Glyph *glyph_of(const world::Font &font, char32_t code)
{
    const auto at = std::lower_bound(font.glyphs.begin(), font.glyphs.end(), code, [](const world::Glyph &g, char32_t c) { return g.code < c; });
    return at != font.glyphs.end() && at->code == code ? &*at : nullptr;
}

render::Quad quad_of(core::Vec2 low, core::Vec2 high, core::Vec2 uv_low, core::Vec2 uv_high, core::Vec4 colour)
{
    render::Quad q;
    q.current = {{{low, uv_low, colour}, {{high.x, low.y}, {uv_high.x, uv_low.y}, colour}, {{low.x, high.y}, {uv_low.x, uv_high.y}, colour}, {high, uv_high, colour}}};
    q.previous = q.current;
    return q;
}

} // namespace

const world::Glyph *ScreenText::find(char32_t code) const { return glyph_of(*font_, code); }

float ScreenText::kerning(char32_t left, char32_t right) const
{
    const auto at = std::lower_bound(font_->kerning.begin(), font_->kerning.end(), std::pair(left, right),
                                     [](const world::Font::Kerning &k, std::pair<char32_t, char32_t> p) { return std::pair(k.left, k.right) < p; });
    return at != font_->kerning.end() && at->left == left && at->right == right ? at->advance : 0;
}

template <class Each>
float ScreenText::walk(float height, std::string_view text, Each &&each) const
{
    float pen = 0;
    char32_t before = 0;
    while (!text.empty()) {
        const char32_t code = next_sign(text);
        const world::Glyph *g = find(code);
        if (!g) continue;
        if (before) pen += kerning(before, code) * height;
        each(*g, pen);
        pen += g->advance * height;
        before = code;
    }
    return pen;
}

float ScreenText::width(float height, std::string_view text) const
{
    return walk(height, text, [](const world::Glyph &, float) {});
}

float ScreenText::write(std::vector<render::Quad> &quads, core::Vec2 at, float height, std::string_view text, core::Vec4 colour) const
{
    at = {std::round(at.x), std::round(at.y)};
    const float edge = std::max(1.0f, std::round(height / 18));
    float width = 0;
    for (const bool dark : {true, false})
        width = walk(height, text, [&](const world::Glyph &g, float pen) {
            if (g.size.x <= 0 || g.size.y <= 0) return;
            core::Vec2 low = at + core::Vec2{pen, 0} + g.offset * height;
            if (dark) low = low + core::Vec2{edge, edge};
            render::Quad q = quad_of(low, low + g.size * height, g.uv_low, g.uv_high, dark ? core::Vec4{0, 0, 0, colour.w * 0.75f} : colour);
            q.texture = {library_, font_->texture};
            quads.push_back(q);
        });
    return width;
}

render::Quad panel(core::Vec2 low, core::Vec2 high, core::Vec4 colour) { return quad_of(low, high, {}, {}, colour); }

bool has_letters(const world::Font &font, std::string_view text)
{
    while (!text.empty())
        if (!glyph_of(font, next_sign(text))) return false;
    return true;
}

} // namespace app
