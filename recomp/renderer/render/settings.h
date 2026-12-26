// What the player chooses. All of it may change between two pictures.
#pragma once
#include <cstdint>

namespace render {

// How the pictures of all that stands in space are read. Menus, HUD and letters are not: always smooth, as with 16 times anisotropy.
enum class TextureFilter : std::uint8_t {
    nearest,                            // the largest level as it is, texel by texel
    own,                                // as the game's data says, the level of detail by the game's own rule: shaders/own_level.glsl
    smooth,                             // between texels and between levels, RenderSettings::anisotropy
};
enum class Quality : std::uint8_t { off, low, medium, high };
// smaa: along the edges of the finished picture. taa: out of the pictures before, moved to where things are now (render/joined.h).
enum class Antialiasing : std::uint8_t { off, smaa, taa };

struct RenderSettings {
    float resolution_scale = 1;         // of the world's picture; HUD and menus are always at the window's size
    bool vsync = true;
    Antialiasing antialiasing = Antialiasing::smaa;
    bool fine_edges = false;            // smaa: fainter edges too, and followed farther
    float sharpness = 0;                // taa: 0..1, of the finished picture (render/shaders/sharp.glsl)
    TextureFilter filter = TextureFilter::smooth;
    int anisotropy = 16;                // smooth: 1..16
    Quality ambient_occlusion = Quality::high;          // the world's own depth only: cars cast none
    float occlusion_strength = 1;       // 0..3
    Quality shadows = Quality::high;    // how fine their outline is; low: medium's, the soft edge from half the reads
    float shadow_softness = 1;          // of their edges, times
    Quality reflections = Quality::high;
    Quality particles = Quality::high;  // medium and high: soft edges; large clouds of smoke smaller than the picture (small_smoke.h)
    float bloom = 0;                    // 0: off
    bool depth_of_field = true;

    // The player's own colours, of the finished picture with all that lies over it.
    float brightness = 0;               // added, -1..1
    float contrast = 1;
    float gamma = 1;
    float saturation = 1;
    float red = 1, green = 1, blue = 1; // times each, after the ones above
    float contrast_after = 1;

    bool hdr = false;                   // asked for; DeviceInfo::hdr says whether the screen can
    float hdr_paper_white = 200;        // nits
    float hdr_peak = 1000;
    bool past_white = true;             // on such a screen the lightest of the world is opened up past white; false: nothing is lighter than white

    friend bool operator==(const RenderSettings &, const RenderSettings &) = default;
};

} // namespace render
