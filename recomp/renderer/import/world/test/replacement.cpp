#include <cctype>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

#include "checks.h"
#include "core/bytes.h"
#include "core/image.h"
#include "core/testing.h"
#include "import/world/chunk_index.h"
#include "import/world/scenery_file.h"

namespace {

namespace fs = std::filesystem;

struct Converted {
    core::Result<world::TrackScene> scene = core::Error{};
    std::vector<std::string> troubles;

    bool tells(std::string_view of) const
    {
        for (const std::string &t : troubles)
            if (t.find(of) != std::string::npos) return true;
        return false;
    }
    int replaced() const
    {
        int count = 0;
        for (const world::Texture &t : scene->assets.textures) count += t.replaced;
        return count;
    }
};

std::string small(std::string_view name)
{
    std::string out;
    for (const char c : name) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

core::Image painted(int width, int height)
{
    core::Image image{width, height, {}};
    for (int i = 0; i < width * height; ++i) image.rgba.insert(image.rgba.end(), {200, static_cast<std::uint8_t>(i & 255), 10, 255});
    return image;
}

// Where a picture's record begins in a file of pictures. Its name is followed by its hash.
std::optional<std::size_t> record_of(const core::Bytes &file, const world::Texture &picture)
{
    constexpr std::size_t kName = 0x08, kHash = 0x20, kRecord = 164;
    for (std::size_t at = 0; at + kRecord <= file.size(); at += 4) {
        if (core::read_at<std::uint32_t>(file, at + kHash) == picture.hash.value && std::memcmp(file.data() + at + kName, picture.name.data(), picture.name.size()) == 0) return at;
    }
    return std::nullopt;
}

constexpr std::size_t kPixelsAt = 0x30, kBlend = 0x76;
constexpr std::byte kNotBlended{0x0a};

void change_record(core::Bytes &file, const world::Texture &picture, std::size_t offset, std::span<const std::uint8_t> bytes)
{
    const std::optional<std::size_t> at = record_of(file, picture);
    if (CHECK(at.has_value())) std::memcpy(file.data() + *at + offset, bytes.data(), bytes.size());
}

// A track file as a modder's tool may leave it: what the picture can do without is broken, and bits and kinds nobody knows are in use.
void break_track(core::Bytes &file)
{
    constexpr std::uint32_t kSection = 0x80034100, kPlaces = 0x34103, kLights = 0x34018, kPolygons = 0x34132, kMarkers = 0x34146, kPathPoints = 0x34149;
    constexpr std::size_t kPlace = 48;                  // bytes of a thing in a section
    const core::Result<disc::ChunkIndex> index = disc::ChunkIndex::of(file);
    if (!CHECK(index.ok())) return;
    auto put = [&](std::span<const std::byte> at, std::size_t offset, std::initializer_list<int> bytes) {
        std::byte *to = file.data() + (at.data() - file.data()) + offset;
        for (const int b : bytes) *to++ = static_cast<std::byte>(b);
    };
    auto body = [&](std::uint32_t id, bool aligned) {
        const disc::Chunk *chunk = index->first(id);
        return CHECK(chunk) ? aligned ? chunk->aligned(16) : chunk->body : std::span<const std::byte>{};
    };
    bool twice = false;
    for (const disc::Chunk &section : index->all(kSection))
        disc::each_chunk(section, [&](const disc::Chunk &part) {
            if (part.id != kPlaces) return;
            const std::span<const std::byte> places = part.aligned(16);
            disc::Record r(places);
            std::optional<int> kind;                    // of the first that stands in the world as it is; the next of another kind becomes one of it
            for (std::size_t at = 0; at + kPlace <= places.size() && !twice; at += kPlace) {
                if (!(r.u16(at + 14) & disc::kInPlace)) continue;
                const int own = r.u16(at + 12);
                if (kind && own != *kind) put(places, at + 12, {*kind & 255, *kind >> 8}), put(places, at + 16, {0, 0, 0x7a, 0x44}), twice = true;            // at x = 1000
                kind = kind.value_or(own);
            }
            if (places.size() >= kPlace) put(places, 15, {std::to_integer<int>(places[15]) | 0x80});             // the first thing: a bit nobody knows
        });
    CHECK(twice);
    put(body(kLights, true), 36, {9});                  // the first light's kind
    put(body(kPolygons, false), 3, {0xff});             // the first polygon's bits: every one of them
    const std::span<const std::byte> markers = body(kMarkers, false);
    for (std::size_t at = 0; at + 24 <= markers.size(); at += 24) put(markers, at + 12, {99, 0, 0, 0});              // no place of the start grid
    put({body(kPathPoints, false).data() - 8, 8}, 0, {0xfe, 0xff, 3, 0});        // not there: another id
}

bool same_pixels(const world::Texture &a, const world::Texture &b) { return a.width == b.width && a.height == b.height && a.rgba == b.rgba; }

} // namespace

void check_replacement(const core::FileTree &data, core::JobPool &jobs, const std::string &folder)
{
    const fs::path root(folder), replace = root / "replace";
    fs::remove_all(root);
    fs::create_directories(replace);
    constexpr const char *kPictures = "TRACKS/TEX11LOCATION.tex";
    for (const char *name : {"TRACKS/TRACKB11.BUN", "TRACKS/TEX11TRACK.tex", kPictures, "GLOBAL/DYNTEX.tex", "GLOBAL/INGAMEB.BUN", "GLOBAL/GLOBALB.BUN"}) {
        const core::Result<core::Bytes> bytes = data.read(name);
        fs::create_directories((root / name).parent_path());
        if (!CHECK(bytes.ok() && core::write_file(root / name, *bytes))) return;
    }
    const core::FileTree own(folder);
    auto convert = [&](const fs::path &replacements = {}) {
        disc::Loading loading(own, jobs, replacements);
        disc::TrackReport report;
        Converted c;
        c.scene = disc::convert_track(loading, 11, world::Direction::forward, report);
        c.troubles = loading.troubles();
        return c;
    };
    const Converted before = convert();
    if (!CHECK(before.scene.ok() && before.troubles.empty())) return;
    const world::AssetLibrary &was = before.scene->assets;
    core::Result<core::Bytes> pack = own.read(kPictures);
    std::vector<const world::Texture *> some;           // that are not blended and have several levels
    for (const world::Texture &t : was.textures) {
        if (t.levels <= 2 || t.width != 128 || some.size() == 4) continue;
        const std::optional<std::size_t> at = record_of(*pack, t);
        if (at && (*pack)[*at + kBlend] == kNotBlended) some.push_back(&t);
    }
    if (!CHECK(some.size() == 4)) return;
    const world::Texture &old = *some[0], &broken = *some[1], &odd = *some[2], &elsewhere = *some[3];

    // one gets another in twice the size
    const core::Image image = painted(old.width * 2, old.height * 2);
    CHECK(core::write_png(replace / (small(old.name) + ".png"), image, true));
    {
        const Converted after = convert();
        if (!CHECK(after.scene.ok() && after.troubles.empty())) return;
        const world::TextureId id = world::find_texture(after.scene->assets, old.hash);
        if (!CHECK(id.valid())) return;
        const world::Texture &t = after.scene->assets[id];
        CHECK(t.replaced && t.width == image.width && t.height == image.height && t.content_id == old.content_id);
        // one level more, and the smallest is the size of the disc's smallest
        CHECK(t.levels == old.levels + 1 && t.level_width(t.levels - 1) == old.level_width(old.levels - 1) && t.level_height(t.levels - 1) == old.level_height(old.levels - 1));
        CHECK(t.rgba.size() == t.level_offset(t.levels));
        CHECK(std::equal(image.rgba.begin(), image.rgba.end(), t.rgba.begin()));
        CHECK(after.replaced() == 1);
        std::printf("data/replace: %s of %d x %d instead of %d x %d, %d levels made\n", t.name.c_str(), t.width, t.height, old.width, old.height, t.levels);
    }

    // in a folder of its own, in letters of any case; one that is no picture, and one of a size that does not fit: the disc's stay
    fs::create_directories(replace / "My Roads" / "new");
    fs::rename(replace / (small(old.name) + ".png"), replace / "My Roads" / "new" / (old.name + ".PNG"));
    const core::Bytes rubbish(100, std::byte{7});
    CHECK(core::write_file(replace / (small(broken.name) + ".png"), rubbish) && core::write_png(replace / (small(odd.name) + ".png"), painted(odd.width * 3 / 2, odd.height), true));
    {
        const Converted after = convert();
        if (!CHECK(after.scene.ok())) return;
        const world::AssetLibrary &is = after.scene->assets;
        CHECK(after.replaced() == 1 && is[world::find_texture(is, old.hash)].replaced);
        CHECK(after.troubles.size() == 2 && after.tells(small(broken.name) + ".png") && after.tells(small(odd.name) + ".png"));
        CHECK(same_pixels(is[world::find_texture(is, broken.hash)], broken) && same_pixels(is[world::find_texture(is, odd.hash)], odd));
        for (const std::string &t : after.troubles) std::printf("data/replace: %s\n", t.c_str());
    }

    // another folder instead of it
    fs::create_directories(root / "other");
    CHECK(core::write_png(root / "other" / (small(elsewhere.name) + ".png"), painted(elsewhere.width, elsewhere.height), true));
    {
        const Converted after = convert(root / "other");
        CHECK(after.scene.ok() && after.troubles.empty() && after.replaced() == 1 && after.scene->assets[world::find_texture(after.scene->assets, elsewhere.hash)].replaced);
    }
    fs::remove_all(replace);
    fs::remove_all(root / "other");

    // A track somebody changed: pixels that are not in the file, a way of blending nobody knows, one that has no shader. It comes all the same.
    constexpr std::uint8_t kNowhere[4] = {0xff, 0xff, 0xff, 0x7f}, kUnknown[1] = {0x11}, kSubtracted[1] = {0x42};
    change_record(*pack, old, kPixelsAt, kNowhere);
    change_record(*pack, broken, kBlend, kUnknown);
    change_record(*pack, odd, kBlend, kSubtracted);
    CHECK(core::write_file(root / kPictures, *pack));
    {
        const Converted after = convert();
        if (!CHECK(after.scene.ok())) return std::printf("%s\n", after.scene.error().c_str()), void();
        const world::AssetLibrary &is = after.scene->assets;
        CHECK(after.tells(old.name) && after.tells(broken.name) && after.tells(odd.name));
        const world::TextureId id = world::find_texture(is, old.hash);
        CHECK(id.valid() && is[id].rgba.size() == is[id].level_offset(is[id].levels) && !is[id].rgba.empty());
        CHECK(same_pixels(is[world::find_texture(is, elsewhere.hash)], elsewhere) && same_pixels(is[world::find_texture(is, broken.hash)], broken));
        for (const std::string &t : after.troubles) std::printf("a changed track: %s\n", t.c_str());
    }

    // things in it that nobody knows, and parts that are broken or not there: the rest of it is what it was
    core::Result<core::Bytes> track = data.read("TRACKS/TRACKB11.BUN");
    if (!CHECK(track.ok())) return;
    break_track(*track);
    const core::Result<core::Bytes> pictures = data.read(kPictures);
    CHECK(core::write_file(root / kPictures, *pictures) && core::write_file(root / "TRACKS/TRACKB11.BUN", *track));
    {
        const Converted after = convert();
        if (!CHECK(after.scene.ok())) return std::printf("%s\n", after.scene.error().c_str()), void();
        const world::TrackScene &is = *after.scene, &had = *before.scene;
        CHECK(is.instances.size() == had.instances.size() && is.sections.size() == had.sections.size() && is.assets.meshes.size() + 4 > had.assets.meshes.size());
        CHECK(is.lights.size() + 1 == had.lights.size() && is.ground.size() >= had.ground.size() && is.start_grid.empty() && had.start_grid.size() == 8);
        CHECK(after.tells("things with unknown bits") && after.tells("ground with unknown bits") && after.tells("lights of an unknown kind"));
        CHECK(after.tells("start grid") && after.tells("path round the track") && after.tells("listed at two places"));
        for (const std::string &t : after.troubles) std::printf("a broken track: %s\n", t.c_str());
    }
    fs::remove_all(root);
}
