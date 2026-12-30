#include "game/pictures.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <span>
#include <tuple>
#include <unordered_map>

#include "core/log.h"
#include "game/old_file.h"
#include "import/common/light_source.h"
#include "import/common/picture_levels.h"
#include "import/common/surface_rule.h"
#include "world/assets.h"

namespace game {
namespace {

constexpr float kHoles = 0.38f;                         // the game leaves out pixels with 48 of 128 or less
constexpr u32 kSettle = 30;                             // frames without a change after which what is no film is no film
constexpr u32 kUnseen = 1800, kSweep = 120;             // frames: how long one stays that nobody shows; between two looks
constexpr u32 kMovieGap = 20;                           // pixels that come again this soon belong to a movie
constexpr u32 kRetry = 60;                              // frames until what the card had no memory for is tried again

std::unordered_map<const NativeTexture *, Picture> g_pictures;
struct Batch {
    world::LibraryId library;
    int shown = 0;                                      // of its pictures, how many are still somebody's
};
std::vector<Batch> g_batches;
struct Leaving {
    world::LibraryId library;
    u32 frame = 0;
};

} // namespace

// One of the port's own larger pictures (letters, dials, the mirror's frame). The game loads its small one anew at each way into the menus and
// out of them, at another place each time, but the pixels shown are the same ones: they lie on the card once, and stay there for a while
// when nobody shows them.
struct KeptPicture {
    std::shared_ptr<const std::vector<u32>> pixels;     // held, so that the address in the key is nobody else's
    world::LibraryId library;
    std::uint64_t bytes = 0;
    int shown = 0;                                      // by how many of the game's
    u32 left = 0;                                       // since which frame by none
};

namespace {

using KeptKey = std::tuple<const std::vector<u32> *, bool, bool, disc::AlphaUse, bool>;                   // the pixels, how they repeat, what their alpha says, letters
std::map<KeptKey, KeptPicture> g_kept;
std::vector<std::pair<const NativeTexture *, u32>> g_refused;                           // the card had no memory for them, and in which frame

std::vector<Leaving> g_leaving;
std::vector<std::pair<world::TextureRef, u32>> g_leaving_pictures;                      // of the ones that change, and since which frame

std::span<const u32> pixels_of(const NativeTexUpload &u) { return u.shared ? std::span<const u32>(*u.shared) : std::span<const u32>(u.px); }

void to_bytes(std::span<const u32> from, u8 *to)
{
    for (const u32 v : from) {
        to[0] = static_cast<u8>(v), to[1] = static_cast<u8>(v >> 8), to[2] = static_cast<u8>(v >> 16);
        to[3] = static_cast<u8>(std::min((v >> 24) * 255 / 128, 255u));       // the console's 128 is all of it
        to += 4;
    }
}

disc::AlphaUse alpha_use(const NativeTexUpload &u, const Picture &shown)
{
    return disc::use_of_alpha(shown.gloss_in_alpha, shown.sees_through, static_cast<float>(u.tex->min_a) / 128, kHoles);
}

world::Texture texture_of(const NativeTexUpload &u, const Picture &shown)
{
    world::Texture t;
    t.name = u.tex->name;
    t.light_source = disc::light_source_of(t.name, shown.name);
    t.width = u.w, t.height = u.h;
    t.levels = 1;
    const auto px = pixels_of(u);
    size_t texels = static_cast<size_t>(u.w) * static_cast<size_t>(u.h);
    while (t.levels < u.levels) {
        const size_t more = static_cast<size_t>(t.level_width(t.levels)) * static_cast<size_t>(t.level_height(t.levels));
        if (texels + more > px.size()) break;
        texels += more, ++t.levels;
    }
    t.rgba.resize(texels * 4);
    to_bytes(px.first(std::min(texels, px.size())), t.rgba.data());
    t.wrap_u = u.repeat_s ? world::Wrap::repeat : world::Wrap::clamp;
    t.wrap_v = u.repeat_t ? world::Wrap::repeat : world::Wrap::clamp;
    t.smooth = u.mag_linear || u.tex->upscaled;
    t.smooth_when_small = u.min_linear;
    t.blend_levels = true;
    const auto use = alpha_use(u, shown);
    if (use != disc::AlphaUse::none && !u.tex->glyphs) disc::fill_hidden_colours(t);
    return t;
}

// The menus' grid as measured from its picture (recomp/runtime/shaders/native.frag, grid_texel): the lines' middles and widths in its
// texels, the steps where one period joins the next.
constexpr float kGridX[36] = {6.106f, 20.660f, 35.000f, 49.340f, 63.894f, 78.047f, 94.106f, 108.660f, 122.106f, 136.660f, 151.000f, 165.340f,
                              180.661f, 195.000f, 207.894f, 222.047f, 236.660f, 251.000f, 265.340f, 279.953f, 294.106f, 308.660f, 323.000f, 337.340f,
                              351.894f, 366.047f, 381.340f, 395.953f, 409.340f, 423.953f, 438.106f, 452.660f, 467.000f, 481.340f, 495.000f, 509.340f};
constexpr float kGridXWidth[36] = {1.677f, 1.920f, 1.788f, 1.920f, 1.677f, 1.912f, 1.677f, 1.920f, 1.677f, 1.920f, 1.788f, 1.920f,
                                   1.894f, 1.968f, 1.677f, 1.912f, 1.892f, 1.968f, 1.891f, 1.912f, 1.677f, 1.920f, 1.788f, 1.920f,
                                   1.677f, 1.912f, 1.891f, 1.912f, 1.891f, 1.912f, 1.677f, 1.920f, 1.788f, 1.920f, 1.380f, 1.920f};
constexpr float kGridY[27] = {3.655f, 18.139f, 30.125f, 44.500f, 58.875f, 73.263f, 87.655f, 102.095f, 116.500f, 130.905f, 145.345f, 159.737f,
                              174.125f, 188.500f, 202.875f, 217.263f, 231.655f, 246.095f, 260.500f, 274.905f, 289.345f, 303.737f, 318.125f, 332.500f,
                              346.875f, 361.263f, 375.655f};
constexpr float kGridYWidth[27] = {2.638f, 1.527f, 2.543f, 2.257f, 2.543f, 2.206f, 2.638f, 2.297f, 2.763f, 2.297f, 2.638f, 2.206f, 2.543f, 2.257f,
                                   2.543f, 2.206f, 2.638f, 2.297f, 2.763f, 2.297f, 2.638f, 2.206f, 2.543f, 2.257f, 2.543f, 2.206f, 2.638f};
constexpr float kGridStepX = 14.3776f, kGridStepY = 14.3636f;
constexpr float kGridWide = 512, kGridHigh = 512;       // what the game's 1.0 is, in texels
constexpr float kPeriodX = kGridX[35] + kGridStepX - kGridX[0], kPeriodY = kGridY[26] + kGridStepY - kGridY[0];
constexpr float kStartX = kGridX[0] - kGridStepX / 2, kStartY = kGridY[0] - kGridStepY / 2;

// How much of a texel is line, over one period in `count` steps; a line's edge fades over `soft` texels.
std::vector<float> grid_cover(std::span<const float> middles, std::span<const float> widths, float start, float period, int count, float soft)
{
    std::vector<float> cover(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const float at = start + (static_cast<float>(i) + 0.5f) * period / static_cast<float>(count);
        for (size_t k = 0; k < middles.size(); ++k)
            cover[static_cast<size_t>(i)] = std::max(cover[static_cast<size_t>(i)], std::clamp((widths[k] / 2 - std::abs(at - middles[k])) / soft + 0.5f, 0.0f, 1.0f));
    }
    return cover;
}

world::Texture grid_picture(const NativeTexUpload &u)
{
    world::Texture t;
    t.name = "GRID";
    t.width = 2048, t.height = 1536, t.levels = 1;
    t.wrap_u = t.wrap_v = world::Wrap::repeat;
    t.smooth = t.blend_levels = true;
    const auto px = pixels_of(u);
    auto texel = [&](int x, int y) {                    // of the game's 512 x 512, whatever size a replacement has
        const size_t at = static_cast<size_t>(y * u.h / 512) * static_cast<size_t>(u.w) + static_cast<size_t>(x * u.w / 512);
        const u32 v = at < px.size() ? px[at] : 0;
        return core::Vec4{static_cast<float>(v & 0xff), static_cast<float>(v >> 8 & 0xff), static_cast<float>(v >> 16 & 0xff), static_cast<float>(v >> 24) * 255 / 128};
    };
    const core::Vec4 upright = texel(20, 94), across = texel(10, 4), gap = texel(149, 94);
    const auto x = grid_cover(kGridX, kGridXWidth, kStartX, kPeriodX, t.width, 0.6f), y = grid_cover(kGridY, kGridYWidth, kStartY, kPeriodY, t.height, 0.6f);
    t.rgba.resize(static_cast<size_t>(t.width) * static_cast<size_t>(t.height) * 4);
    u8 *to = t.rgba.data();
    for (const float cy : y)
        for (const float cx : x) {
            const core::Vec4 &line = cx >= cy ? upright : across;
            const float c = std::max(cx, cy);
            const float out[4] = {gap.x + (line.x - gap.x) * c, gap.y + (line.y - gap.y) * c, gap.z + (line.z - gap.z) * c, upright.w * c};
            for (const float v : out) *to++ = static_cast<u8>(std::clamp(v + 0.5f, 0.0f, 255.0f));
        }
    disc::complete_levels(t, std::bit_width(static_cast<unsigned>(std::max(t.width, t.height))), disc::AlphaUse::see_through, kHoles);
    return t;
}

// It gives up what it is shown by.
void leave(Picture &p)
{
    if (p.batch >= 0 && --g_batches[static_cast<size_t>(p.batch)].shown == 0) remove_later(g_batches[static_cast<size_t>(p.batch)].library);
    if (p.kept && --p.kept->shown == 0) p.kept->left = g_frame_no;
    if (p.batch < 0 && !p.kept && p.ref.valid()) remove_later(p.ref);                   // it was written over until now
    p.batch = -1;
    p.kept = nullptr;
    p.ref = {};
}

bool is_film(const char *name) { return !strncmp(name, "MOVIE_", 6) || !strncmp(name, "PANELMOVIE", 10); }

// Of the kept ones that nobody shows, the longest unseen go until the rest take no more than this.
void trim_kept(std::uint64_t most)
{
    std::uint64_t unseen = 0;
    for (const auto &[key, k] : g_kept) unseen += k.shown == 0 ? k.bytes : 0;
    while (unseen > most) {
        auto oldest = g_kept.end();
        for (auto at = g_kept.begin(); at != g_kept.end(); ++at)
            if (at->second.shown == 0 && (oldest == g_kept.end() || at->second.left < oldest->second.left)) oldest = at;
        unseen -= oldest->second.bytes;
        remove_later(oldest->second.library);
        g_kept.erase(oldest);
    }
}

std::uint64_t room_for_unseen()
{
    static const std::uint64_t room = [] {
        const render::DeviceInfo &card = engine().device();
        return std::uint64_t{!card.integrated && card.memory_bytes < 2ull << 30 ? 64u : 256u} << 20;
    }();
    return room;
}

// The card has no memory for them now: the decoder hands them over again in a while.
void refuse(const NativeTexture *source) { g_refused.emplace_back(source, g_frame_no); }

void ask_again()
{
    std::erase_if(g_refused, [](const auto &r) {
        if (g_frame_no - r.second < kRetry) return false;
        std::lock_guard hold(g_native_tex_mutex);
        const_cast<NativeTexture *>(r.first)->loaded = false;
        return true;
    });
}

// What came as fast as a film but is none (the cars of the car select, stepped through quickly) and has stood still since is a picture like the
// others again: the decoder hands it over once more, and it gets its smaller levels. Until then the one that is there is shown.
void settle()
{
    if (g_frame_no % kSettle) return;
    for (auto &[source, p] : g_pictures) {
        if (!p.changes || p.film || !p.source || g_frame_no - p.made < kSettle) continue;
        p.changes = false;
        p.times = 0;
        std::lock_guard hold(g_native_tex_mutex);
        const_cast<NativeTexture *>(p.source)->loaded = false;
    }
}

void sweep()
{
    if (g_frame_no % kSweep) return;
    for (auto at = g_pictures.begin(); at != g_pictures.end();) {
        Picture &p = at->second;
        std::lock_guard hold(g_native_tex_mutex);
        if (g_frame_no - p.source->frame < kUnseen) {
            ++at;
            continue;
        }
        const_cast<NativeTexture *>(p.source)->loaded = false;          // the decoder hands it over again when it is asked for
        leave(p);
        at = g_pictures.erase(at);
    }
    trim_kept(room_for_unseen());
}

void show_kept(Picture &p, KeptPicture &k)
{
    ++k.shown;                                          // before it gives up what may be the same one
    leave(p);
    p.kept = &k;
    p.ref = {k.library, world::TextureId{0}};
}

// The race's own larger pictures: what the game's names for them are.
bool shown_in_races(const char *name, int track)
{
    for (const char *whole : {"RVM", "RVM_MASK", "01", "02", "03", "GO", "FONT_POSITION", "FONT_HUD", "BUTTONSOUT"})
        if (!strcmp(name, whole)) return true;
    char map[16];
    snprintf(map, sizeof map, "TRACK%02d_MAP", track);
    return !strncmp(name, "3RDPERSON_", 10) || !strcmp(name, map);
}

} // namespace

PictureWords picture_words(u32 info)
{
    PictureWords w;
    w.blend = LB(info + 118);
    w.gloss_in_alpha = LB(info + 116) != 0;
    w.sorted = LB(info + 77) != 0;
    w.see_through = LB(info + 79) != 0;
    w.writes_depth = LB(info + 80) != 0;
    w.layer = static_cast<s8>(LB(info + 117));
    w.order = disc::draw_order(static_cast<s8>(LB(info + 41)), w.sorted);
    return w;
}

Picture *picture_of(u32 info)
{
    if (!info) return nullptr;
    const NativeTexture *t = native_texture(info, g_frame_no);
    if (!t || !t->w) return nullptr;
    Picture &p = g_pictures[t];
    if (!p.source) {
        p.source = t;
        p.changes = p.film = is_film(t->name);
    }
    if (p.asked != g_frame_no) {                        // each frame: another track's picture may lie where the last one's did
        p.asked = g_frame_no;
        p.gloss_in_alpha = LB(info + 116) != 0;
        p.sees_through = LB(info + 118) != 0x0a && !p.gloss_in_alpha;
        p.name = {LW(info + 32)};
    }
    return &p;
}

core::Vec2 grid_place(core::Vec2 st) { return {(st.x * kGridWide - kStartX) / kPeriodX, (st.y * kGridHigh - kStartY) / kPeriodY}; }

void remove_later(world::LibraryId library) { g_leaving.push_back({library, g_frame_no}); }
void remove_later(world::TextureRef changing) { g_leaving_pictures.push_back({changing, g_frame_no}); }

void pictures_spare() { trim_kept(0); }

void pictures_for_race(bool loading, int track)
{
    constexpr u32 kTable = 0x70, kCount = 0x74, kInfoSize = 0xa4, kName = 8, kPixels = 0x90;          // TexturePack; TextureInfo
    static std::vector<std::pair<u32, u32>> known;      // the packs that were looked through, by their tables
    if (track <= 0) {
        known.clear();
        return;
    }
    static u32 racing;                                  // frames of the race so far: what was not read by then does not come
    racing = loading ? 0 : racing + 1;
    if (racing > 300) return;
    int packs = 0;
    for (u32 pack = LW(var::TexturePackList); pack && pack != var::TexturePackList && packs < 1000; pack = LW(pack), ++packs) {
        const u32 table = LW(pack + kTable), count = LW(pack + kCount);
        if (!table || count > 20000 || std::find(known.begin(), known.end(), std::pair(pack, table)) != known.end()) continue;
        bool all = true;
        for (u32 i = 0; i < count; ++i) {
            const u32 info = table + i * kInfoSize;
            if (!shown_in_races(reinterpret_cast<const char *>(host(info + kName)), track)) continue;
            if (!LW(info + kPixels)) {
                all = false;                            // not read yet
                continue;
            }
            const NativeTexture *t = native_texture(info, g_frame_no);
            const bool there = t && g_pictures.contains(t);
            (void)picture_of(info);
            if (!there && !loading) return;             // the race is seen already: one a frame
        }
        if (all) known.emplace_back(pack, table);
    }
}

void pictures_flush(std::vector<Change> &changes)
{
    static std::vector<NativeTexUpload> uploads;
    uploads.clear();
    native_texture_take_uploads(uploads);

    world::AssetLibrary fresh;
    std::vector<Picture *> owners;
    std::vector<const NativeTexUpload *> sources;
    struct Larger {                                     // of the ones that are kept, those the card has not
        KeptKey key;
        const NativeTexUpload *source;
        world::Texture picture;
        std::vector<Picture *> owners;
    };
    std::vector<Larger> larger;
    for (const NativeTexUpload &u : uploads) {
        Picture &p = g_pictures[u.tex];
        p.source = u.tex;
        p.is_grid = !strcmp(u.tex->name, "GRID");
        if (const bool film = is_film(u.tex->name); film != p.film) p.film = p.changes = film, p.times = 0;          // another picture lies there now
        if (p.is_grid || (u.shared && !p.film)) p.changes = false, p.times = 0;                                      // the same pixels each time they come
        else if (p.times++ && g_frame_no - p.made < kMovieGap && p.times > 2) p.changes = true;
        p.made = g_frame_no;
        p.width = u.w, p.height = u.h;
        if (u.shared && !p.changes && !p.is_grid) {
            const KeptKey key{u.shared.get(), u.repeat_s, u.repeat_t, alpha_use(u, p), u.tex->glyphs};
            if (const auto had = g_kept.find(key); had != g_kept.end()) {
                show_kept(p, had->second);
                continue;
            }
            auto at = std::find_if(larger.begin(), larger.end(), [&](const Larger &l) { return l.key == key; });
            if (at == larger.end()) at = larger.insert(at, {key, &u, {}, {}});
            at->owners.push_back(&p);
            continue;
        }
        if (!p.changes) {
            owners.push_back(&p);
            sources.push_back(&u);
            continue;
        }
        if (p.batch >= 0 || p.kept || !p.ref.valid() || p.made_width != u.w || p.made_height != u.h) {     // a film's own pictures and its HD ones take turns
            leave(p);
            const auto made = engine().add_picture(u.w, u.h);
            if (!made) {
                core::log_error("picture {}: {}", u.tex->name, made.error());
                pictures_spare();
                refuse(u.tex);
                continue;
            }
            p.ref = *made;
            p.made_width = u.w, p.made_height = u.h;
        }
        std::vector<std::uint8_t> bytes(static_cast<size_t>(u.w) * static_cast<size_t>(u.h) * 4);
        to_bytes(pixels_of(u).first(bytes.size() / 4), bytes.data());
        changes.push_back([ref = p.ref, bytes = std::move(bytes)](render::Renderer &r) { r.update_picture(ref, bytes); });
    }
    if (!owners.empty()) {
        fresh.name = "pictures";
        fresh.textures.resize(owners.size());
        engine_jobs().parallel_for(owners.size(), 1, [&](std::size_t first, std::size_t last) {
            for (std::size_t i = first; i < last; ++i) fresh.textures[i] = owners[i]->is_grid ? grid_picture(*sources[i]) : texture_of(*sources[i], *owners[i]);
        });
        const auto library = engine().add_library(fresh);
        if (!library) {                                 // what they showed before stays until then
            core::log_error("pictures: {}", library.error());
            pictures_spare();
            for (const Picture *p : owners) refuse(p->source);
        } else {
            g_batches.push_back({*library, static_cast<int>(owners.size())});
            for (size_t i = 0; i < owners.size(); ++i) {
                leave(*owners[i]);
                owners[i]->ref = {*library, world::TextureId{static_cast<std::uint32_t>(i)}};
                owners[i]->batch = static_cast<int>(g_batches.size()) - 1;
            }
        }
    }
    if (!larger.empty()) {
        engine_jobs().parallel_for(larger.size(), 1, [&](std::size_t first, std::size_t last) {
            for (std::size_t i = first; i < last; ++i) larger[i].picture = texture_of(*larger[i].source, *larger[i].owners.front());
        });
        for (Larger &l : larger) {
            world::AssetLibrary one;
            one.name = l.source->tex->name;
            one.textures.push_back(std::move(l.picture));
            const std::uint64_t bytes = one.textures.front().rgba.size();
            const auto library = engine().add_library(one);
            if (!library) {
                core::log_error("pictures: {}", library.error());
                pictures_spare();
                for (const Picture *p : l.owners) refuse(p->source);
                continue;
            }
            KeptPicture &k = g_kept[l.key] = {.pixels = l.source->shared, .library = *library, .bytes = bytes};
            for (Picture *p : l.owners) show_kept(*p, k);
        }
    }
    settle();
    ask_again();
    sweep();
    std::erase_if(g_leaving_pictures, [](const auto &l) {
        if (g_frame_no - l.second < 4) return false;
        engine().remove_picture(l.first);
        return true;
    });
    std::erase_if(g_leaving, [](const Leaving &l) {
        if (g_frame_no - l.frame < 4) return false;
        engine().remove_library(l.library);
        return true;
    });
}

} // namespace game
