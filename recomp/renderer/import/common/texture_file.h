// The packs of pictures in one file: what each picture is, and its pixels when asked for.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/files.h"
#include "core/name.h"
#include "core/result.h"
#include "import/loading.h"
#include "world/material.h"
#include "world/texture.h"

namespace disc {

enum class BlendWord : std::uint8_t { opaque, lerp, add, subtract };

struct PictureRecord {
    std::string name;
    core::NameHash hash;
    core::NameHash pixels_of;           // another picture whose pixels it shows with a palette of its own; none: its own
    int width = 0, height = 0, bits = 0;
    int levels = 1;                     // on the disc
    std::vector<int> buffer_widths;     // by level
    std::vector<bool> scattered;        // by level
    std::size_t pixels_at = 0;          // in the file
    std::size_t palette_at = 0;

    BlendWord blend = BlendWord::opaque;
    bool see_through = false;           // drawn with the blended ones, after all that is solid
    bool sorted = false;
    bool writes_depth = true;
    bool gloss_in_alpha = false;
    int layer = 0;                      // 1, 2: lies on another surface
    int order = 0;
    bool repeats_u = false, repeats_v = false;
    bool smooth = true;
    bool smooth_when_small = false;     // where a pixel takes in more than a texel
    bool blend_levels = true;
    int level_words = 0, steepness = 0; // own_level.h, PictureMeasure
    world::TextureScroll scroll;
    // How the picture lies on its surface, as a number: equal ones lie alike.
    unsigned laid() const { return unsigned{repeats_u} | unsigned{repeats_v} << 1 | unsigned{smooth} << 2 | unsigned{blend_levels} << 3 | unsigned{smooth_when_small} << 4; }
    std::string unknown;                // words of the record nobody has met yet, by name; empty for every picture of the disc
};

// Pictures that go round: at each change a surface with one of them gets the image of the one after it, and stays all else that its own
// record says (how it blends, how it lies: PictureRecord::laid).
struct PictureChange {
    std::string name;
    core::NameHash hash;                // the first one
    float per_second = 0;
    bool in_real_time = false;          // by the clock that a pause does not stop
    std::vector<core::NameHash> pictures;
};

struct TextureFile {
    std::string name;
    std::shared_ptr<const core::Bytes> bytes;
    std::vector<PictureRecord> pictures;
    std::vector<PictureChange> changes;

    const PictureRecord *find(core::NameHash hash) const;
};

core::Result<TextureFile> read_texture_file(Loading &loading, std::string_view name);

// The picture with the smaller levels the disc has, or the replacement for it if there is one (Loading::replacement): name.png or name@id.png, id
// being Texture::content_id as eight hex digits, a whole number of times larger than the disc's. One that cannot be used is told to the loading, and
// the disc's stays.
core::Result<world::Texture> unpack_texture(const TextureFile &file, const PictureRecord &picture, Loading &loading);

// How many levels a replacement `width` texels wide is to have: the smallest one is no smaller than the smallest the disc has of the picture.
int levels_of_replacement(const TextureFile &file, const PictureRecord &picture, int width);

} // namespace disc
