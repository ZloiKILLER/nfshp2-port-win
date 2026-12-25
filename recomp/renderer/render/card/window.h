// The window's pictures.
#pragma once
#include "render/card/frame.h"

namespace render {

// What a window can show: with white as the lightest, and past it.
struct WindowFormats {
    Format plain = Format::bgra8;       // no conversion by the card
    Format bright = Format::none;       // none: the window shows nothing past white
    bool hdr10 = false;                 // of the bright one: HDR10's own scale; else 1 is 80 nits (scRGB)
};

class Window {
public:
    Window() = default;
    virtual ~Window() = default;
    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;

    virtual void ask(int width, int height, bool vsync) = 0;                // taken up at the next acquire
    virtual void show_past_white(bool past) = 0;                            // likewise
    virtual void can_show(const WindowFormats &formats) = 0;                // the screen shows other things now than when the window was made
    // The next picture to draw into, or null: there is no area (minimised), or `answer` says something went wrong.
    virtual Image *acquire(DrawnFrame &frame, Answer &answer) = 0;
    virtual Answer present() = 0;       // the one acquired last; its frame has been submitted
};

} // namespace render
