#include "app/overlay.h"

#include <algorithm>
#include <cmath>

#include "app/controls.h"

namespace app {
namespace {

void write_help(std::vector<render::Quad> &quads, const ScreenText &letters, core::Vec2 at, float line, float width)
{
    const std::vector<KeyLine> &list = key_list();
    float keys = 0, meanings = 0;
    for (const KeyLine &k : list) {
        keys = std::max(keys, letters.width(line, k.keys));
        meanings = std::max(meanings, letters.width(line, k.meaning));
    }
    const float gap = line, edge = line * 0.7f;
    const float all = keys + gap + meanings + 2 * edge;
    if (all > width - 2 * at.x && line > 6) {        // a small window: smaller letters
        write_help(quads, letters, at, std::max(6.0f, line * (width - 2 * at.x) / all * 0.99f), width);
        return;
    }
    const float high = line * 1.25f * static_cast<float>(list.size()) + 2 * edge;
    quads.push_back(panel(at, at + core::Vec2{all, high}, {0.02f, 0.03f, 0.05f, 0.72f}));
    float y = at.y + edge;
    for (const KeyLine &k : list) {
        letters.write(quads, {at.x + edge, y}, line, k.keys, {1, 0.82f, 0.35f, 1});
        letters.write(quads, {at.x + edge + keys + gap, y}, line, k.meaning);
        y += line * 1.25f;
    }
}

} // namespace

void write_overlay(std::vector<render::Quad> &quads, const ScreenText &letters, int width, int height, const OverlayText &text)
{
    const float line = std::max(13.0f, std::round(static_cast<float>(height) / 42));
    core::Vec2 at{line * 0.8f, line * 0.6f};
    auto write = [&](const std::string &s, core::Vec4 colour) {
        if (s.empty()) return;
        const float whole = letters.width(line, s), room = static_cast<float>(width) - 2 * at.x;
        letters.write(quads, at, whole > room && room > 0 ? line * room / whole : line, s, colour);
        at.y += line * 1.2f;
    };
    write(text.card, {1, 1, 1, 1});
    write(text.track, {0.85f, 0.9f, 1, 1});
    write(text.news, {1, 0.82f, 0.35f, 1});
    if (text.help) write_help(quads, letters, {at.x, at.y + line * 0.5f}, line, static_cast<float>(width));
    for (std::size_t i = 0; i < quads.size(); ++i) quads[i].owner = i + 1;
}

} // namespace app
