#include "import/world/sun.h"

#include <algorithm>
#include <array>
#include <format>

namespace disc {
namespace {

constexpr std::uint32_t kSun = 0x34202;
constexpr int kVersion = 2;                             // the game passes over any other
constexpr std::size_t kLayers = 6, kLayerBytes = 36;
constexpr std::array<std::string_view, 5> kPictures{"SUNCENTER", "SUNHALO", "SUNMAJORRAYS", "SUNMINORRAYS", "SUNRING"};
// The Mediterranean's sun is a hard white disc, a lamp in the face on a screen that shows more than white. The other places have a soft one:
// there it is theirs.
constexpr int kMediterranean = 3;                       // a track's first digit
constexpr std::string_view kSoftSun = "TRACKS/TEX61LOCATION.tex";
constexpr float kPicture = 512;                         // the console's picture is as many pixels wide; on a 4:3 screen that is
constexpr float kPixelsAcross = kPicture * 3 / 4;       // so many to the screen's height,
constexpr float kPixelsDown = 444;                      // which shows so many of its lines
constexpr float kSpot = 16;                             // the game counts what of 32 x 32 pixels round the sun is open sky

} // namespace

core::Result<world::Sun> read_sun(const ChunkIndex &file, int track, LibraryBuilder &builder)
{
    world::Sun sun;
    const Chunk *chunk = file.first(kSun);
    if (!chunk) return sun;
    Record r(chunk->aligned(16));
    if (r.s32(0) != kVersion) return sun;
    sun.present = true;
    sun.position = r.vec3(4);
    sun.shadow_position = r.vec3(16);
    sun.spot = {kSpot / kPixelsAcross, kSpot / kPixelsDown};
    world::TextureId soft_sun;
    float reach = 0;                                    // the largest disc: the game's sweep begins and ends that far outside the picture
    for (std::size_t i = 0; i < kLayers; ++i)
        if (r.s32(28 + i * kLayerBytes) == 0) reach = std::max(reach, r.f32(28 + i * kLayerBytes + 12));
    for (std::size_t i = 0; i < kLayers; ++i) {
        const std::size_t at = 28 + i * kLayerBytes;
        const int picture = r.s32(at), blend = r.s32(at + 4);
        world::SunLayer layer;
        layer.intensity = r.f32(at + 8);
        if (layer.intensity == 0) continue;             // an unused one
        if (picture < 0 || picture >= static_cast<int>(kPictures.size()) || blend < 0 || blend > 1)
            return core::Error{std::format("the sun's layer {}: unknown picture {} or blending {}", i, picture, blend)};
        layer.texture = builder.add_texture(core::name_hash(kPictures[static_cast<std::size_t>(picture)]));
        if (picture == 0 && track / 10 == kMediterranean) {
            if (!soft_sun.valid()) soft_sun = builder.add_texture_of(kSoftSun, core::name_hash(kPictures[0]));
            layer.texture_past_white = soft_sun;
        }
        layer.adds = blend == 1;
        layer.size = {r.f32(at + 12) / kPixelsAcross, r.f32(at + 12) / kPixelsDown};              // its pixels are not square
        layer.offset = {r.f32(at + 16) / kPixelsAcross, r.f32(at + 20) / kPixelsDown};
        auto part = [&](std::size_t c) { return static_cast<float>(r.u8(at + 24 + c)) / 128.0f; };
        layer.colour = {part(0), part(1), part(2), 1};  // its alpha is worked out from how much of the sun is seen
        const float sweep = r.f32(at + 32) * 2 * core::kPi;
        layer.angle = static_cast<float>(r.s32(at + 28)) * (2 * core::kPi / 65536.0f) + sweep / 2;
        layer.sweep = sweep * kPicture / (kPicture + 2 * reach);
        layer.behind_all = i == 0;
        sun.layers.push_back(layer);
    }
    if (!r.good()) return core::Error{"the sun is cut short"};
    return sun;
}

} // namespace disc
