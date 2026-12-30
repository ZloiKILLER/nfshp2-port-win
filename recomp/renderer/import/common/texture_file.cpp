#include "import/common/texture_file.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <format>

#include "core/deflate.h"
#include "core/image.h"
#include "import/common/chunks.h"
#include "import/common/light_source.h"
#include "import/common/packed_picture.h"

namespace disc {
namespace {

constexpr std::uint32_t kPack = 0xb0300001, kPackRecords = 0x30300003, kPackPixels = 0x30300004;
constexpr std::uint32_t kChanges = 0xb0300100, kChangeRecords = 0x30300102, kChangePictures = 0x30300103;
constexpr std::size_t kRecordBytes = 164, kChangeBytes = 52, kChangePictureBytes = 16;

PictureRecord read_record(Record r, std::size_t pixels)
{
    PictureRecord p;
    p.name = r.text(0x08, 24);
    p.hash = r.hash(0x20);
    p.width = r.s16(0x24);
    p.height = r.s16(0x26);
    p.bits = r.u8(0x28);
    p.order = r.s8(0x29);
    p.pixels_at = pixels + r.u32(0x30);
    p.palette_at = pixels + r.u32(0x34);
    p.pixels_of = r.hash(0x40);
    const int wrap = r.u8(0x4c);
    p.repeats_u = (wrap & 1) != 0;
    p.repeats_v = (wrap & 2) != 0;
    p.sorted = r.u8(0x4d) != 0;
    p.see_through = r.u8(0x4f) != 0;
    p.writes_depth = r.u8(0x50) != 0;
    // the shrinking filter: 0 nearest, 1 smooth, both without levels; 2 and 3 nearest, 4 and 5 smooth with them, 3 and 5 blending two
    const int smaller = r.u8(0x70);
    p.levels = smaller >= 2 ? 1 + std::clamp<int>(r.s8(0x6e), 0, 6) : 1;
    p.smooth = r.u8(0x6f) != 0;
    p.smooth_when_small = smaller == 1 || smaller >= 4;
    p.blend_levels = smaller == 3 || smaller >= 5;
    p.steepness = r.u8(0x71);
    p.level_words = r.s16(0x72);
    if ((p.level_words & 0x800) != 0) p.level_words -= 0x1000;              // twelve bits with a sign
    for (std::size_t i = 0; i < static_cast<std::size_t>(p.levels); ++i) {
        p.buffer_widths.push_back(r.u8(0x54 + i * 4));
        p.scattered.push_back(r.s8(0x55 + i * 4) == 1);
    }
    p.gloss_in_alpha = r.u8(0x74) != 0;
    p.layer = r.s8(0x75);
    const int blend = r.u8(0x76);
    p.blend = blend == 0x44 ? BlendWord::lerp : blend == 0x48 ? BlendWord::add : blend == 0x42 ? BlendWord::subtract : BlendWord::opaque;
    const int scroll = r.u8(0x79);
    auto know = [&](bool known, const char *what, int value) {
        if (!known) p.unknown += std::format("{}{} {:#x}", p.unknown.empty() ? "" : ", ", what, value);
    };
    know(blend == 0x0a || blend == 0x44 || blend == 0x48 || blend == 0x42, "blend", blend);
    know(scroll <= 2, "scroll", scroll);
    know(wrap <= 3, "wrap", wrap);
    know(smaller <= 5, "shrinking filter", smaller);
    know(r.u8(0x6f) <= 1, "growing filter", r.u8(0x6f));
    know(p.steepness <= 1, "steepness of levels", p.steepness);
    know(p.bits == 4 || p.bits == 8 || p.bits == 32, "bits a pixel", p.bits);
    know(r.u8(0x4e) == 0, "texture function", r.u8(0x4e));
    if (scroll != 0) p.scroll = {{r.f32(0x7c), r.f32(0x80)}, scroll == 2 ? r.f32(0x84) : 0.0f};
    return p;
}

// A replacement names a picture in small letters, all but letters, digits and . _ - turned to _.
std::string replacement_name(std::string_view name)
{
    std::string out(name);
    for (char &c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        c = std::isalnum(u) || c == '.' || c == '_' || c == '-' ? static_cast<char>(std::tolower(u)) : '_';
    }
    return out;
}

world::AlphaKind alpha_of(const world::Texture &t)
{
    world::AlphaKind kind = world::AlphaKind::opaque;
    for (std::size_t i = 3; i < t.level_bytes(0); i += 4) {
        if (t.rgba[i] == 255) continue;
        if (t.rgba[i] != 0) return world::AlphaKind::smooth;
        kind = world::AlphaKind::cut;
    }
    return kind;
}

const PictureRecord *with_pixels(const TextureFile &file, const PictureRecord &picture) { return picture.pixels_of.valid() ? file.find(picture.pixels_of) : &picture; }

} // namespace

const PictureRecord *TextureFile::find(core::NameHash hash) const
{
    const auto at = std::find_if(pictures.begin(), pictures.end(), [&](const PictureRecord &p) { return p.hash == hash; });
    return at == pictures.end() ? nullptr : &*at;
}

core::Result<TextureFile> read_texture_file(Loading &loading, std::string_view name)
{
    auto bytes = loading.file(name);
    if (!bytes) return core::Error{bytes.error()};
    TextureFile file{std::string(name), *bytes, {}, {}};
    bool good = true;
    const bool whole = each_chunk(**bytes, [&](const Chunk &chunk) {
        if (chunk.id == kPack) {
            std::span<const std::byte> records;
            std::size_t pixels = 0;
            good = each_chunk(chunk, [&](const Chunk &part) {
                if (part.id == kPackRecords) records = part.body;
                if (part.id == kPackPixels) pixels = (part.place + 127) / 128 * 128;
            }) && good;
            for (std::size_t at = 0; at + kRecordBytes <= records.size(); at += kRecordBytes)
                file.pictures.push_back(read_record(Record(records.subspan(at, kRecordBytes)), pixels));
        } else if (chunk.id == kChanges) {
            std::span<const std::byte> records, pictures;
            good = each_chunk(chunk, [&](const Chunk &part) {
                if (part.id == kChangeRecords) records = part.body;
                if (part.id == kChangePictures) pictures = part.body;
            }) && good;
            std::size_t next = 0;
            for (std::size_t at = 0; at + kChangeBytes <= records.size(); at += kChangeBytes) {
                Record r(records.subspan(at, kChangeBytes));
                PictureChange c{r.text(0, 24), r.hash(24), static_cast<float>(r.s32(32)), r.s32(36) == 1, {}};
                for (int i = 0; i < r.s32(28); ++i) {
                    Record entry(pictures.subspan(std::min(next, pictures.size())));
                    c.pictures.push_back(entry.hash(0));
                    next += kChangePictureBytes;
                }
                file.changes.push_back(std::move(c));
            }
            good = good && next <= pictures.size();
        }
    });
    if (!whole || !good) return core::Error{file.name + ": a broken file of pictures"};
    return file;
}

core::Result<world::Texture> unpack_texture(const TextureFile &file, const PictureRecord &picture, Loading &loading)
{
    const PictureRecord *source = with_pixels(file, picture);
    const std::span<const std::byte> bytes = *file.bytes;
    if (!source || picture.width <= 0 || picture.height <= 0) return core::Error{std::format("{}: picture {} has no pixels", file.name, picture.name)};

    world::Texture t;
    t.name = picture.name;
    t.hash = picture.hash;
    t.light_source = light_source_of(t.name, t.hash);
    t.width = source->width;
    t.height = source->height;
    t.levels = source->levels;
    t.wrap_u = picture.repeats_u ? world::Wrap::repeat : world::Wrap::clamp;
    t.wrap_v = picture.repeats_v ? world::Wrap::repeat : world::Wrap::clamp;
    t.smooth = picture.smooth;
    t.smooth_when_small = picture.smooth_when_small;
    t.blend_levels = picture.blend_levels;
    t.rgba.resize(t.level_offset(t.levels));

    std::size_t at = source->pixels_at;
    for (int level = 0; level < t.levels; ++level) {
        const std::size_t l = static_cast<std::size_t>(level);
        PackedPicture packed{t.level_width(level), t.level_height(level), source->bits, source->buffer_widths[l], source->scattered[l], {}, {}};
        // Half a page of picture memory: it cannot lie in that memory's order and is in rows, whatever a mod's file says of it.
        if (level > 0 && packed.bits == 4 && packed.width == 128 && packed.height == 64 && packed.buffer_width == 2) packed.scattered = false;
        if (at > bytes.size() || packed.pixel_bytes() > bytes.size() - at || picture.palette_at > bytes.size() ||
            packed.palette_bytes() > bytes.size() - picture.palette_at)
            return core::Error{std::format("{}: picture {} is cut short", file.name, picture.name)};
        packed.pixels = bytes.subspan(at, packed.pixel_bytes());
        packed.palette = bytes.subspan(picture.palette_at, packed.palette_bytes());
        if (level == 0) t.content_id = core::crc32(packed.palette, core::crc32(packed.pixels));
        if (!unpack_picture(packed, std::span(t.rgba).subspan(t.level_offset(level), t.level_bytes(level))))
            return core::Error{std::format("{}: picture {} cannot be read", file.name, picture.name)};
        at += packed.pixel_bytes();
    }

    const std::string name = replacement_name(picture.name);
    for (const std::string &other : {std::format("{}@{:08x}", name, t.content_id), name}) {
        const std::filesystem::path at_disk = loading.replacement(other);
        if (at_disk.empty()) continue;
        const auto read = core::read_file(at_disk);
        auto image = read ? core::decode_png(*read) : core::Result<core::Image>(core::Error{read.error()});
        if (!image) {
            loading.tell(std::format("{}.png: {}", other, image.error()));
            continue;
        }
        const int times = image->width / t.width;
        if (times < 1 || image->width != times * t.width || image->height != times * t.height) {
            loading.tell(std::format("{}.png is {} x {}: it has to be a whole number of times {} x {}", other, image->width, image->height, t.width, t.height));
            continue;
        }
        t.width = image->width;
        t.height = image->height;
        t.rgba = std::move(image->rgba);
        t.levels = 1;                                   // LibraryBuilder::finish makes the rest
        t.replaced = true;
        break;
    }
    t.alpha = alpha_of(t);
    return t;
}

int levels_of_replacement(const TextureFile &file, const PictureRecord &picture, int width)
{
    const PictureRecord *source = with_pixels(file, picture);
    return source && source->width > 0 ? source->levels + std::bit_width(static_cast<unsigned>(width / source->width)) - 1 : 1;
}

} // namespace disc
