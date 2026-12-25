// Lines of letters as quads of the frame.
#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

#include "render/frame.h"
#include "world/font.h"
#include "world/ids.h"

namespace app {

class ScreenText {
public:
    // `font` lives longer than this; its texture is in `library`.
    ScreenText(const world::Font &font, world::LibraryId library) : font_(&font), library_(library) {}

    // The top left corner of the line, pixels of the window; `height` from line to line. UTF-8; a sign the font lacks is left out.
    // Returns the width. With a dark edge below and to the right, so that it can be read on a white wall.
    float write(std::vector<render::Quad> &quads, core::Vec2 at, float height, std::string_view text, core::Vec4 colour = {1, 1, 1, 1}) const;
    float width(float height, std::string_view text) const;

private:
    template <class Each>
    float walk(float height, std::string_view text, Each &&each) const;
    const world::Glyph *find(char32_t code) const;
    float kerning(char32_t left, char32_t right) const;

    const world::Font *font_;
    world::LibraryId library_;
};

// A plain rectangle.
render::Quad panel(core::Vec2 low, core::Vec2 high, core::Vec4 colour);

// Can every sign of `text` be written with it?
bool has_letters(const world::Font &font, std::string_view text);

} // namespace app
