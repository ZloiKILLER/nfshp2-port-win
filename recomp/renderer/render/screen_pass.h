// Passes over a whole picture, for what draws one player's view.
#pragma once
#include <initializer_list>

#include "render/player_view.h"

namespace render {

struct ComposePush {                    // compose.frag
    Vec4 rt, tint{1, 1, 1, 0}, light{0, 1, 0, 0};
};

// The layout has four pictures; what a shader does not read shows black.
void bind_screen(const PictureContext &c, std::initializer_list<Bound> entries);

template <class T>
void screen_pass(const PictureContext &c, Pipe pipe, Image &to, bool clear, std::initializer_list<Bound> from, const T &values)
{
    c.commands.use(to, Use::color_target, true);
    const ColorTarget target{.image = &to, .clear = clear, .forget = !clear};
    c.commands.begin_pass({.colors = {&target, 1}, .extent = to.extent()});
    c.commands.bind(pipe);
    bind_screen(c, from);
    c.commands.constants(values);
    c.commands.draw(3);
    c.commands.end_pass();
    c.commands.use(to, Use::sampled);
}

} // namespace render
