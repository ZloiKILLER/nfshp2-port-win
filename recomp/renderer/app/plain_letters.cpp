#include "app/plain_letters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "app/small_levels.h"

namespace app {
namespace {

// A letter: how far the pen goes, and its strokes. A stroke is a run of points, two signs each: x and y in units of 1/12 of a capital's
// height, y down from its top (c is the line letters stand on, g the lowest there is).
struct Letter {
    int advance;
    const char *strokes;
};
constexpr std::array<Letter, 95> kLetters = {{
    {5, ""}, {4, "1018 1b1c"}, {7, "1013 5053"}, {10, "301c 705c 0484 0888"}, {10, "82602002042666888a6c2c0a 404c"},     // space ! " # $
    {10, "800c 1030331310 59797c5c59"}, {10, "8c141230506263080a2c5c87"}, {3, "1013"}, {5, "30121a3c"}, {5, "10323a1c"},    // % & ' ( )
    {10, "4149 1377 1773"}, {10, "434b 0787"}, {4, "2b2c1e"}, {10, "1777"}, {4, "1b1c"}, {9, "700c"},                       // * + , - . /
    {10, "2060828a6c2c0a0220"}, {10, "13404c 1c7c"}, {10, "02206082840c8c"}, {10, "02206082846636 66888a6c2c0a"}, {10, "6c600888"},
    {10, "8010052464868a6c2c0a"}, {10, "826020020a2c6c8a87652507"}, {10, "00803c"}, {10, "206082846626040220 26080a2c6c8a8866"},
    {10, "85672705022060828a6c2c0a"}, {4, "1415 1b1c"}, {4, "2425 2b2c1e"}, {9, "73077b"}, {10, "0585 0989"}, {9, "03770b"},    // 0-9 : ; < = >
    {10, "02206082844748 4b4c"}, {10, "68483644646888826020020a2c6c"},                                                     // ? @
    {10, "0c408c 1979"}, {10, "0c006082846606 66888a6c0c"}, {10, "826020020a2c6c8a"}, {10, "000c5c8983500000"}, {9, "80000c8c 0666"},
    {9, "80000c 0666"}, {10, "826020020a2c6c8a8747"}, {10, "000c 808c 0686"}, {4, "101c"}, {8, "606a4c2c0a"}, {10, "000c 8007 348c"},
    {9, "000c7c"}, {10, "0c0047808c"}, {10, "0c008c80"}, {10, "2060828a6c2c0a0220"}, {10, "0c006082856707"}, {10, "2060828a6c2c0a0220 588d"},
    {10, "0c006082856707 478c"}, {10, "82602002042666888a6c2c0a"}, {10, "0080 404c"}, {10, "000a2c6c8a80"}, {10, "004c80"}, {10, "002c456c80"},
    {10, "008c 800c"}, {10, "004680 464c"}, {10, "00800c8c"},                                                              // A-Z
    {5, "30101e3e"}, {9, "007c"}, {5, "10303e1e"}, {9, "144074"}, {10, "0e8e"}, {5, "1033"},                                // [ \ ] ^ _ `
    {9, "152454767c 7727090a2c5c7a"}, {9, "000c 062454767a5c2c0a"}, {9, "765424060a2c5c7a"}, {9, "707c 765424060a2c5c7a"},
    {9, "0878765424060a2c5c7a"}, {7, "5040222c 0454"}, {9, "747e5g2g0f 765424060a2c5c7a"}, {9, "000c 062454767c"}, {4, "141c 1011"},
    {5, "343e1g0g 3031"}, {8, "000c 6409 277c"}, {5, "101a2c"}, {10, "040c 062434464c 466474868c"}, {9, "040c 062454767c"},
    {9, "2454767a5c2c0a0624"}, {9, "040g 062454767a5c2c0a"}, {9, "747g 765424060a2c5c7a"}, {7, "040c 062454"},
    {9, "75641405071868797b6c1c0b"}, {7, "202a4c5c 0454"}, {9, "040a2c5c7a 747c"}, {8, "043c64"}, {10, "042c466c84"}, {9, "047c 740c"},
    {8, "043c 641g"}, {9, "04740c7c"},                                                                                     // a-z
    {6, "4030222517292c3e4e"}, {4, "101g"}, {6, "0010222537292c1e0e"}, {10, "08266886"},                                    // { | } ~
}};

constexpr int kUnit = 5;                                // pixels
constexpr int kEdge = 1;                                // units round a letter in its cell
constexpr int kCellWide = 64, kCellHigh = 96, kAcross = 16;
constexpr float kHalfStroke = 0.78f;                    // units

int digit(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

float away_from(core::Vec2 p, core::Vec2 a, core::Vec2 b)
{
    const core::Vec2 along = b - a, to = p - a;
    const float l = core::dot(along, along);
    return core::length(to - along * (l > 0 ? std::clamp(core::dot(to, along) / l, 0.0f, 1.0f) : 0.0f));
}

void draw(const char *strokes, std::uint8_t *cell, int row_bytes)
{
    struct Line {
        core::Vec2 a, b;
    };
    std::vector<Line> lines;
    bool goes_on = false;
    core::Vec2 last;
    for (const char *s = strokes; *s;) {
        if (*s == ' ') {
            goes_on = false;
            ++s;
            continue;
        }
        const core::Vec2 p{static_cast<float>(digit(s[0]) + kEdge), static_cast<float>(digit(s[1]) + kEdge)};
        if (goes_on) lines.push_back({last, p});
        last = p;
        goes_on = true;
        s += 2;
    }
    for (int y = 0; y < kCellHigh; ++y)
        for (int x = 0; x < kCellWide; ++x) {
            const core::Vec2 p{(static_cast<float>(x) + 0.5f) / kUnit, (static_cast<float>(y) + 0.5f) / kUnit};
            float nearest = 1e9f;
            for (const Line &l : lines) nearest = std::min(nearest, away_from(p, l.a, l.b));
            const float cover = std::clamp((kHalfStroke - nearest) * kUnit + 0.5f, 0.0f, 1.0f);
            cell[y * row_bytes + x * 4 + 3] = static_cast<std::uint8_t>(cover * 255 + 0.5f);
        }
}

} // namespace

PlainLetters make_plain_letters()
{
    PlainLetters out;
    constexpr int kDown = static_cast<int>((kLetters.size() + kAcross - 1) / kAcross);
    constexpr int kWidth = kCellWide * kAcross, kHeight = kCellHigh * kDown;
    world::Texture &t = out.picture;
    t.name = "PLAIN LETTERS";
    t.width = kWidth;
    t.height = kHeight;
    t.alpha = world::AlphaKind::smooth;
    t.wrap_u = t.wrap_v = world::Wrap::clamp;
    t.rgba.assign(static_cast<std::size_t>(kWidth) * kHeight * 4, 255);
    for (std::size_t i = 3; i < t.rgba.size(); i += 4) t.rgba[i] = 0;

    out.font.name = "PLAIN";
    for (std::size_t i = 0; i < kLetters.size(); ++i) {
        const int column = static_cast<int>(i) % kAcross, row = static_cast<int>(i) / kAcross;
        draw(kLetters[i].strokes, &t.rgba[static_cast<std::size_t>((row * kCellHigh * kWidth + column * kCellWide) * 4)], kWidth * 4);
        // A letter's square: its cell but for the pixels at the rim, so that smaller levels do not show the neighbour.
        world::Glyph g;
        g.code = static_cast<char32_t>(32 + i);
        const float left = static_cast<float>(column * kCellWide), top = static_cast<float>(row * kCellHigh);
        constexpr float kWide = static_cast<float>(kCellWide - 4), kHigh = static_cast<float>(kCellHigh - 4);
        g.uv_low = {left / kWidth, top / kHeight};
        g.uv_high = {(left + kWide) / kWidth, (top + kHigh) / kHeight};
        constexpr float kLine = 18;                     // units from line to line: the font's height
        g.size = {kWide / kUnit / kLine, kHigh / kUnit / kLine};
        g.offset = {-static_cast<float>(kEdge) / kLine, 0};
        g.advance = static_cast<float>(kLetters[i].advance) / kLine;
        out.font.glyphs.push_back(g);
    }
    add_small_levels(t);
    return out;
}

} // namespace app
