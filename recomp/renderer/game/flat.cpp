#include "game/flat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/squares_before.h"
#include "game/engine.h"
#include "game/old_file.h"
#include "game/pictures.h"
#include "game/views.h"
#include "game/wide.h"
#include "movie_hd.h"
#include "pclang.h"

bool native_photo_busy();                               // engine.cpp

namespace game {
namespace {

constexpr float kAcross = 512, kLines = 444;            // the screen in the game's numbers: of its 448 lines a television showed 444
constexpr float kPutElsewhere = 64;                     // of them: what goes farther in a step was put there, not moved
constexpr float kOpaque = 1000;                         // an alpha that makes any but nothing whole
constexpr int kMirrorTarget = 7;
constexpr unsigned long long kFrontPiece = 1ull << 59;  // with an owner's number: its piece over the car select's dark sheet
constexpr unsigned long long kNamed = 4;                // of an owner's number, from bit 60 on: a thing by its name (native_hud_shows, wide.cpp)
constexpr float kShownAbove = 48.0f / 128;              // of a picture that is not blended: the part of it whose alpha is more is there, whole

// The game lays the mirror's frame over the mirror's own picture, and over that a black mask that is added: it changes no colour, only leaves
// its alpha there, and by that alpha the picture is shown. Here the mask cuts what it would lie on (render::Quad::mask).
enum class What : unsigned char { picture, mirror, over_mirror, mirror_mask, over_view };
inline bool in_mirror_numbers(What what) { return what == What::over_mirror || what == What::mirror_mask; }
struct Square {
    What what = What::picture;
    u32 info = 0;                                       // TextureInfo
    const Picture *picture = nullptr;
    unsigned at = 0;                                    // of wide_vertices(): four corners, TL TR BR BL
    NativeVertex own[4];                                // over the mirror: in its picture's numbers, not on the screen; over a view: in the view's
    bool under_mask = false;                            // over the mirror: a flash, not the frame
    SquareOwner owner;
    render::Blend blend = render::Blend::lerp;
    float alpha = -1;                                   // the same everywhere; below 0: the corners' own
    float cut = 0;                                      // render::Quad::alpha_cut
    bool back = false, repeats = false, letter = false;
    int target = 0;
    // the order it is drawn in among the squares of its layer
    bool sorted = false;                                // by z, after those that are not
    int bucket = 0;
    float z = 0;                                        // sorted: far first
    int depth = 0;                                      // not sorted: what lies nearer covers
    u32 image = 0;
};
std::vector<Square> g_layer, g_squares;                 // the layer being drawn; all before it, in order

struct KeptOwner {                                      // what one thing on the screen was a step before
    std::vector<unsigned> indices;
    std::vector<app::Square> squares;
    core::Vec2 way;                                     // how far it went in that step
};
std::unordered_map<unsigned long long, KeptOwner> g_before, g_now;
WindowSize g_window_before;
bool g_wide_before = false;

struct Mix {
    render::Blend blend = render::Blend::lerp;
    float alpha = -1, cut = 0;
    bool shows = true;
};
// (A - B) * C + D of the console: A, B, D 0 its own colour, 1 what is behind, 2 nothing; C 0 its alpha, 1 the alpha behind, 2 the fixed one
Mix mix_of(int a, int b, int c, int d, int fixed)
{
    Mix m;
    if (c == 2) m.alpha = static_cast<float>(fixed) / 128;
    if (d == 1 && a == b) m.shows = false;
    else if (d == 1 && a == 0 && b == 1) m.blend = render::Blend::lerp;
    else if (d == 1 && a == 0) m.blend = render::Blend::add;
    else if (d == 1 && b == 0) m.blend = render::Blend::take;
    else m.alpha = kOpaque;
    return m;
}

void add(u32 info, const NativeVertex (&corners)[4], const Mix &mix, bool sorted, float z, int depth)
{
    static unsigned key;                                // whose it is goes by a number no two squares of a frame share
    Square s;
    s.info = info;
    s.target = g_drawing.target_id;
    const bool flash = g_drawing.stage == Stage::sun;   // a rocket's: in every view's own numbers
    s.what = g_drawing.stage == Stage::mirror_frame || (flash && s.target == kMirrorTarget) ? What::over_mirror : flash ? What::over_view : info == mirror_texture() ? What::mirror : What::picture;
    if (g_drawing.stage == Stage::mirror_frame && info == LW(var::pTextureInfoRVMMask)) s.what = What::mirror_mask;
    s.under_mask = flash;
    if (s.what == What::mirror) {
        if (!view_place(3).drawn) return;
    } else {
        s.picture = picture_of(info);
        if (!s.picture) return;
    }
    s.blend = mix.blend, s.alpha = mix.alpha, s.cut = mix.cut;
    s.back = g_drawing.stage == Stage::back_layers;
    s.sorted = sorted, s.z = z, s.depth = depth;
    s.bucket = static_cast<s8>(LB(info + 41)) < 0 ? 7 : std::min<int>(LB(info + 41), 7);
    s.image = LW(info + 140);
    NativeVertex v[4];
    std::copy(corners, corners + 4, v);
    if (s.picture) {
        const NativeTexture &t = *s.picture->source;
        s.repeats = (t.repeat_s || t.repeat_t) && !wide_continues(info);
        // A letter is an upright square whose places in the sheet lie half a texel in: it shows its own cell, edge to edge.
        if (t.glyphs && !t.repeat_s && !t.repeat_t && v[0].w == 1 && v[2].w == 1 && v[0].x == v[3].x && v[1].x == v[2].x && v[0].y == v[1].y && v[2].y == v[3].y) {
            const float s0 = 0.5f / static_cast<float>(1 << LB(info + 0x48)), t0 = 0.5f / static_cast<float>(1 << LB(info + 0x49));
            for (NativeVertex &p : v) p.s -= s0, p.t -= t0;
            s.letter = true;
        }
    }
    if (in_mirror_numbers(s.what) || s.what == What::over_view) std::copy(v, v + 4, s.own);
    else s.at = wide_square(target_at(s.target), info, v, ++key, s.owner);
    g_layer.push_back(std::move(s));
}

struct Block {                                          // the part of the window the 512 x 444 lie on
    float left = 0, top = 0, width = 0, height = 0;
    core::Vec2 at(float x, float y) const { return {left + x / kAcross * width, top + y / kLines * height}; }
};
Block block_now()
{
    const app::PictureBox box = picture_now();
    return {static_cast<float>(box.left), static_cast<float>(box.top), static_cast<float>(box.width), static_cast<float>(box.height)};
}

core::Vec4 colour_of(const NativeVertex &v, float alpha)
{
    return {static_cast<float>(v.r) / 128, static_cast<float>(v.g) / 128, static_cast<float>(v.b) / 128, alpha >= 0 ? alpha : static_cast<float>(v.a) / 128};
}

// The game draws the grid of one player's car select over the car, and it went across a van or a bus, which are tall enough to reach it. (On
// the two players' screen the game itself has it behind the cars.) So here it lies in the view, round the car. Between the two the game has a
// dark sheet that hides the car while another one is loaded, but not the grid: what the sheet hides of the grid comes over it again.
bool is_car_sheet(const Square &s) { return s.picture && !strcmp(s.picture->source->name, "FADEOVERLAY"); }
float over_the_sheet(float alpha, float sheet) { return alpha * sheet / (1 - alpha * (1 - sheet)); }           // the two together: `alpha`

// A letter behind an edge, more of it there in the step before: that much of its cell is shown, and a place the edge has all of tells of none.
void with_more_of_it(render::Quad &q)
{
    const core::Vec2 a = q.previous[0].uv, b = q.previous[3].uv, now{std::min(q.current[0].uv.x, q.current[3].uv.x), std::min(q.current[0].uv.y, q.current[3].uv.y)};
    if (std::abs(a.x - b.x) < 1e-5f || std::abs(a.y - b.y) < 1e-5f) return;
    const core::Vec2 half = q.cell.low - now;
    q.cell.low = {std::min(q.cell.low.x, std::min(a.x, b.x) + half.x), std::min(q.cell.low.y, std::min(a.y, b.y) + half.y)};
    q.cell.high = {std::max(q.cell.high.x, std::max(a.x, b.x) - half.x), std::max(q.cell.high.y, std::max(a.y, b.y) - half.y)};
}

// Where the pieces of one thing on the screen come from in the pictures between two steps. named: the port's menu has said which of its rows
// this is (native_hud_shows), so it is the same one however far it went.
void between_steps(std::vector<render::Quad> &quads, const std::vector<int> &mine, const std::vector<unsigned> &indices, unsigned long long who, float unit)
{
    const bool named = who >> 60 == kNamed;
    KeptOwner &now = g_now[who];
    now.indices = indices;
    for (const int i : mine) now.squares.push_back(quads[static_cast<std::size_t>(i)].current);
    const auto known = g_before.find(who);
    if (known == g_before.end()) return;
    const KeptOwner &before = known->second;
    const std::vector<int> same = app::same_pieces(before.indices, before.squares, indices, now.squares, unit);
    if (same.empty()) return;
    std::vector<app::Square> there, here;               // the pieces that were there a step before: as they were, as they are
    for (std::size_t i = 0; i < mine.size(); ++i)
        if (same[i] >= 0) there.push_back(before.squares[static_cast<std::size_t>(same[i])]), here.push_back(now.squares[i]);
    float farthest = 0;
    bool clear_before = true, clear_now = true;
    core::Vec2 way;
    for (std::size_t i = 0, n = 0; i < mine.size(); ++i) {
        if (same[i] < 0) continue;
        const float unseen = quads[static_cast<std::size_t>(mine[i])].alpha_cut;
        for (std::size_t k = 0; k < 4; ++k) {
            const render::QuadCorner &a = there[n][k], &b = here[n][k];
            const core::Vec2 d = b.position - a.position;
            farthest = std::max({farthest, std::abs(d.x), std::abs(d.y)});
            way = way + d;
            clear_before &= a.colour.w <= unseen, clear_now &= b.colour.w <= unseen;
        }
        ++n;
    }
    const float each = 0.25f / static_cast<float>(there.size());
    now.way = {way.x * each, way.y * each};
    if (clear_before && !clear_now) return;             // it appears
    if (farthest > kPutElsewhere * unit && !named) {
        const core::Vec2 a = before.way, b = now.way;
        const float la = std::hypot(a.x, a.y), lb = std::hypot(b.x, b.y);
        if (!(la > 0.5f * unit && lb > 0 && a.x * b.x + a.y * b.y > 0.5f * la * lb && lb <= 3 * la + kPutElsewhere * unit)) return;
    }
    const std::vector<app::SquareBefore> from = app::squares_before(there, here, unit);
    for (std::size_t i = 0, n = 0; i < mine.size(); ++i) {
        render::Quad &q = quads[static_cast<std::size_t>(mine[i])];
        if (same[i] < 0) {                              // it came in over the edge: with the rest of the text
            for (render::QuadCorner &c : q.previous) c.position = c.position - now.way;
            continue;
        }
        q.previous = from[n].corners;
        if (from[n].cut && q.cell.high.x > q.cell.low.x) with_more_of_it(q);
        ++n;
    }
}

world::TextureRef plain_white()
{
    static world::TextureRef made = [] {
        world::AssetLibrary own;
        own.name = "white";
        world::Texture t;
        t.name = "white", t.width = t.height = 4, t.levels = 1;
        t.rgba.assign(4 * 4 * 4, 255);
        own.textures.push_back(std::move(t));
        const auto library = engine().add_library(own);
        return library ? world::TextureRef{*library, world::TextureId{0}} : world::TextureRef{};
    }();
    return made;
}

void plain(std::vector<render::Quad> &quads, core::Vec2 low, core::Vec2 high, core::Vec4 colour)
{
    render::Quad q;
    q.texture = plain_white();
    q.current = {{{{low.x, low.y}, {0, 0}, colour}, {{high.x, low.y}, {1, 0}, colour}, {{low.x, high.y}, {0, 1}, colour}, {{high.x, high.y}, {1, 1}, colour}}};
    q.previous = q.current;
    quads.push_back(q);
}

// Digits and capitals of 5 x 7 squares: how many pictures a second, and "SAVED".
float width_of(std::string_view text, float dot) { return static_cast<float>(text.size()) * 6 * dot + 2 * dot; }
void small_text(std::vector<render::Quad> &quads, std::string_view text, float x, float y, float dot)
{
    static constexpr struct {
        char letter;
        unsigned char rows[7];
    } kLetters[] = {{'0', {14, 17, 19, 21, 25, 17, 14}}, {'1', {4, 12, 4, 4, 4, 4, 14}}, {'2', {14, 17, 1, 2, 4, 8, 31}}, {'3', {31, 2, 4, 2, 1, 17, 14}},
                    {'4', {2, 6, 10, 18, 31, 2, 2}}, {'5', {31, 16, 30, 1, 1, 17, 14}}, {'6', {6, 8, 16, 30, 17, 17, 14}}, {'7', {31, 1, 2, 4, 8, 8, 8}},
                    {'8', {14, 17, 17, 14, 17, 17, 14}}, {'9', {14, 17, 17, 15, 1, 2, 12}},
                    {'A', {14, 17, 17, 31, 17, 17, 17}}, {'B', {30, 17, 17, 30, 17, 17, 30}}, {'C', {14, 17, 16, 16, 16, 17, 14}}, {'D', {30, 17, 17, 17, 17, 17, 30}},
                    {'E', {31, 16, 16, 30, 16, 16, 31}}, {'F', {31, 16, 16, 30, 16, 16, 16}}, {'G', {14, 17, 16, 23, 17, 17, 15}}, {'H', {17, 17, 17, 31, 17, 17, 17}},
                    {'I', {14, 4, 4, 4, 4, 4, 14}}, {'J', {7, 2, 2, 2, 2, 18, 12}}, {'K', {17, 18, 20, 24, 20, 18, 17}}, {'L', {16, 16, 16, 16, 16, 16, 31}},
                    {'M', {17, 27, 21, 21, 17, 17, 17}}, {'N', {17, 17, 25, 21, 19, 17, 17}}, {'O', {14, 17, 17, 17, 17, 17, 14}}, {'P', {30, 17, 17, 30, 16, 16, 16}},
                    {'Q', {14, 17, 17, 17, 21, 18, 13}}, {'R', {30, 17, 17, 30, 20, 18, 17}}, {'S', {15, 16, 16, 14, 1, 1, 30}}, {'T', {31, 4, 4, 4, 4, 4, 4}},
                    {'U', {17, 17, 17, 17, 17, 17, 14}}, {'V', {17, 17, 17, 17, 17, 10, 4}}, {'W', {17, 17, 17, 21, 21, 21, 10}}, {'X', {17, 17, 10, 4, 10, 17, 17}},
                    {'Y', {17, 17, 17, 10, 4, 4, 4}}, {'Z', {31, 1, 2, 4, 8, 16, 31}}};
    plain(quads, {x, y}, {x + width_of(text, dot), y + 9 * dot}, {0, 0, 0, 1});
    x += dot, y += dot;
    for (const char letter : text) {
        for (const auto &l : kLetters)
            if (l.letter == letter)
                for (int row = 0; row < 7; ++row)
                    for (int first = 0; first < 5; ++first) {
                        if (!(l.rows[row] >> (4 - first) & 1)) continue;
                        int last = first;
                        while (last + 1 < 5 && l.rows[row] >> (3 - last) & 1) ++last;
                        const float top = y + static_cast<float>(row) * dot;
                        plain(quads, {x + static_cast<float>(first) * dot, top}, {x + static_cast<float>(last + 1) * dot, top + dot}, {1, 1, 1, 1});
                        first = last;
                    }
        x += 6 * dot;
    }
}

// The word in the language in use, in capitals and without their accents.
std::string saved_word()
{
    static constexpr char kPlain[65] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";          // Latin-1 from 0xc0 on
    std::string word;
    for (const char ch : tr("SAVED")) {
        const unsigned code = static_cast<unsigned char>(ch);
        const char c = static_cast<char>(toupper(static_cast<unsigned char>(code >= 0xc0 ? kPlain[code - 0xc0] : ch)));
        if ((c >= 'A' && c <= 'Z') || c == ' ') word += c;
    }
    return word;
}

std::chrono::steady_clock::time_point g_saved_until;

} // namespace

void flat_begin() { g_layer.clear(), g_squares.clear(); }

void flat_flush()
{
    // Those that are not sorted: by the picture's bucket, in it picture by picture as each first came, pictures cut from one image
    // together; and what lies nearer over what lies behind it. After them the sorted ones, the farthest first.
    struct Rank {
        int depth = 0, bucket = 0, picture = 0;
    };
    std::vector<std::pair<Rank, int>> solid;
    std::vector<int> sorted;
    std::vector<u32> pictures[8];
    for (const Square &s : g_layer) {
        if (s.sorted) continue;
        auto &list = pictures[s.bucket];
        if (std::find(list.begin(), list.end(), s.info) != list.end()) continue;
        const auto sister = s.image ? std::find_if(list.begin(), list.end(), [&](u32 p) { return LW(p + 140) == s.image; }) : list.end();
        list.insert(sister == list.end() ? list.end() : sister + 1, s.info);
    }
    for (int i = 0; i < static_cast<int>(g_layer.size()); ++i) {
        const Square &s = g_layer[static_cast<size_t>(i)];
        if (s.sorted) sorted.push_back(i);
        else {
            const auto &list = pictures[s.bucket];
            solid.push_back({{s.depth, s.bucket, static_cast<int>(std::find(list.begin(), list.end(), s.info) - list.begin())}, i});
        }
    }
    std::stable_sort(solid.begin(), solid.end(), [](const auto &a, const auto &b) {
        return std::tie(a.first.depth, a.first.bucket, a.first.picture) < std::tie(b.first.depth, b.first.bucket, b.first.picture);
    });
    std::stable_sort(sorted.begin(), sorted.end(), [](int x, int y) {
        const Square &a = g_layer[static_cast<size_t>(x)], &b = g_layer[static_cast<size_t>(y)];
        if (a.bucket != b.bucket) return a.bucket < b.bucket;
        if (a.z != b.z) return a.z > b.z;
        return a.z < 0 ? x < y : x > y;
    });
    for (const auto &s : solid) g_squares.push_back(g_layer[static_cast<size_t>(s.second)]);
    for (const int i : sorted) g_squares.push_back(g_layer[static_cast<size_t>(i)]);
    g_layer.clear();
}

// The square of a car's colour lies one unit over its row's strip in the leaderboard, and both are of one layer. The disc has most of these
// pictures as blended ones that come late (after the strips), but silver, the NFS Editions' and the police's as whole ones that come first:
// the strip lay over their right edge (issue 142). They are whole either way, so here every paint's is as most are.
void paint_squares_alike()
{
    constexpr u32 kPaintBytes = 64, kPaintSquare = 48;                                              // SkinInfo
    constexpr u32 kOrder = 41, kBlended = 79, kWritesDepth = 80, kBlend = 118;                      // TextureInfo
    if (!picture_fixes()) return;
    const u32 paints = LW(var::SkinInfoTable), count = LW(var::NumSkinInfo);
    int changed = 0;
    for (u32 i = 0; paints && i < count; ++i) {
        const u32 info = call(fn::TextureInfoByHash, {LW(paints + i * kPaintBytes + kPaintSquare), 0, 0});
        if (!info || LB(info + kBlended)) continue;
        SB(info + kOrder, 5), SB(info + kBlended, 1), SB(info + kWritesDepth, 0), SB(info + kBlend, 0x44);
        ++changed;
    }
    if (changed) fprintf(stderr, "paints: %d squares are drawn in the order of the others\n", changed);
}

void scene_filters()
{
    flat_flush();                                       // what the views had of squares lies under the menus
    const u32 info = LW(var::pTextureInfoFilterGrey);
    if (!LW(var::DrawScreenFilters) || !info) return;
    for (int player = 0; player < 2; ++player) {
        const u32 view = view_at(player + 1), target = target_of(view), filter = var::aFilters + static_cast<u32>(player) * 16;
        if (!target || !LB(filter + 12)) continue;       // eFilter
        g_drawing = {Stage::filters, view, target, player + 1, static_cast<int>(LW(target))};
        const float w = static_cast<float>(LW(target + 0x1c)), h = static_cast<float>(LW(target + 0x20));
        const auto word = [filter](u32 at) { return static_cast<int>(LB(filter + at)); };
        NativeVertex v[4]{};
        for (int i = 0; i < 4; ++i) {
            v[i].x = i == 1 || i == 2 ? w : 0, v[i].y = i >= 2 ? h : 0, v[i].w = 1;
            v[i].s = i == 1 || i == 2 ? 1.0f : 0.0f, v[i].t = i >= 2 ? 1.0f : 0.0f;
            v[i].r = LB(filter + 4), v[i].g = LB(filter + 5), v[i].b = LB(filter + 6), v[i].a = LB(filter + 7);
        }
        const Mix mix = mix_of(word(8), word(9), word(10), word(11), word(13));
        if (mix.shows) add(info, v, mix, false, 0, 0);
    }
    g_drawing = {};
    flat_flush();
}

void flat_end(render::Frame &frame)
{
    flat_flush();
    wide_end_frame();
    const WindowSize window = engine_window();
    const Block block = block_now();
    const auto &vertices = wide_vertices();
    if (window.width != g_window_before.width || window.height != g_window_before.height || wide_now() != g_wide_before) g_before.clear();
    g_window_before = window, g_wide_before = wide_now();
    g_now.clear();
    if (window.width <= 0) return;

    // clips: the screen; the two players' parts of it; the mirror
    const core::Vec2 size{static_cast<float>(window.width), static_cast<float>(window.height)};
    frame.clips.assign(4, {{block.left, block.top}, {block.left + block.width, block.top + block.height}});
    for (int id = 1; id <= 2; ++id)
        if (view_place(id).drawn) {
            const render::Rect &p = view_place(id).place;
            frame.clips[static_cast<size_t>(id)] = {{p.low.x * size.x, p.low.y * size.y}, {p.high.x * size.x, p.high.y * size.y}};
        }

    // the mirror where the wide rules put it; without its picture's last columns
    bool has_mirror = false;
    render::Rect mirror;
    for (const Square &s : g_squares) {
        if (s.what != What::mirror) continue;
        const NativeVertex *v = &vertices[s.at];
        const auto [x0, x1] = std::minmax({v[0].x, v[1].x, v[2].x, v[3].x});
        const auto [y0, y1] = std::minmax({v[0].y, v[1].y, v[2].y, v[3].y});
        mirror = {block.at(x0, y0), block.at(x1, y1)};
        frame.clips[3] = mirror;
        has_mirror = true;
    }
    const auto on_mirror = [&mirror](const NativeVertex &p) {           // out of the numbers of its picture, which is shown the other way round
        const float whole = (mirror.high.x - mirror.low.x) / (1 - 2.0f / 256);
        return core::Vec2{mirror.low.x + (1 - p.x / 256) * whole, mirror.low.y + p.y / 64 * (mirror.high.y - mirror.low.y)};
    };
    world::TextureRef mask;
    render::Rect mask_place;
    for (const Square &s : g_squares) {
        if (s.what != What::mirror_mask) continue;
        const auto [first, last] = std::minmax_element(s.own, s.own + 4, [](const NativeVertex &a, const NativeVertex &b) { return a.s + a.t < b.s + b.t; });
        mask = ref_of(s.picture), mask_place = {on_mirror(*first), on_mirror(*last)};
    }

    struct Pieces {
        std::vector<int> quads;
        std::vector<unsigned> indices;
    };
    std::vector<render::Quad> *const lists[] = {&frame.quads, &frame.back_quads, &frame.round_quads};
    std::unordered_map<unsigned long long, Pieces> of_one[std::size(lists)];
    const auto put = [&](std::size_t list, const Square &s, render::Quad q) {
        if (q.owner && g_cfg.hud_smooth) {
            Pieces &pieces = of_one[list][q.owner];
            pieces.quads.push_back(static_cast<int>(lists[list]->size()));
            pieces.indices.push_back(s.owner.index);
        }
        lists[list]->push_back(std::move(q));
    };
    std::vector<const Square *> order;
    const bool has_view = view_place(1).drawn || view_place(2).drawn;           // a menu without a car: nothing for them to lie behind
    const bool grid_round_car = has_view && wide_car_select() && picture_fixes();
    float sheet = 0;                                    // how much the car select's dark sheet hides
    for (const Square &s : g_squares)
        if (!in_mirror_numbers(s.what)) {
            order.push_back(&s);
            if (s.what == What::mirror)                 // its frame right after it
                for (const Square &f : g_squares)
                    if (f.what == What::over_mirror) order.push_back(&f);
        }
    for (const Square *at : order) {
        const Square &s = *at;
        render::Quad q;
        if (s.what == What::mirror) q.texture = engine().view_picture(render::ViewKind::mirror);
        else q.texture = ref_of(s.picture);
        if (!q.texture.valid()) continue;
        q.blend = s.blend, q.repeats = s.repeats;
        if (s.what != What::mirror) q.alpha_cut = s.cut;
        q.smooth = !s.picture || s.picture->source->mag_linear || s.picture->source->upscaled;
        const u32 target = target_at(s.target);
        const float ox = static_cast<float>(static_cast<s32>(LW(target + 0x14))), oy = static_cast<float>(static_cast<s32>(LW(target + 0x18)));
        const NativeVertex *v = s.what == What::over_mirror || s.what == What::over_view ? s.own : &vertices[s.at];
        // the flash over a player's view keeps its shape on a wide picture, about the view's middle
        const float middle = static_cast<float>(static_cast<s32>(LW(target + 0x1c))) / 2, narrow = block.height * 4 / 3 / block.width;
        static constexpr std::size_t kFrom[4] = {0, 1, 3, 2};           // TL TR BL BR out of TL TR BR BL
        const bool grid = s.picture && s.picture->is_grid;
        for (std::size_t i = 0; i < 4; ++i) {
            const NativeVertex &p = v[kFrom[i]];
            render::QuadCorner &c = q.current[i];
            if (s.what == What::over_mirror) c.position = on_mirror(p);
            else c.position = block.at(ox + (s.what == What::over_view ? middle + (p.x - middle) * narrow : p.x), oy + p.y);
            c.q = p.w;
            c.uv = {p.s * p.w, p.t * p.w};
            if (grid) c.uv = grid_place({p.s, p.t}), c.q = 1;
            c.colour = colour_of(p, s.what == What::mirror ? kOpaque : s.alpha);
        }
        if (grid) q.repeats = true;
        // The frame reaches a little past the mask and hides its edge.
        if (s.what == What::mirror || (s.what == What::over_mirror && s.under_mask)) q.mask = mask, q.mask_place = mask_place;
        if (s.letter && s.picture->width > 0) {
            const core::Vec2 a = q.current[0].uv, b = q.current[3].uv;
            const float half_u = 0.5f / static_cast<float>(s.picture->width), half_v = 0.5f / static_cast<float>(s.picture->height);
            q.cell = {{std::min(a.x, b.x) + half_u, std::min(a.y, b.y) + half_v}, {std::max(a.x, b.x) - half_u, std::max(a.y, b.y) - half_v}};
            if (q.cell.high.x <= q.cell.low.x || q.cell.high.y <= q.cell.low.y) q.cell = {};
        }
        q.clip = s.what == What::over_mirror ? 3 : s.target == 1 || s.target == 2 ? static_cast<std::uint16_t>(s.target) : 0;
        q.owner = s.owner.who;
        q.previous = q.current;
        if (is_car_sheet(s)) sheet = std::clamp(q.current[0].colour.w, 0.0f, 1.0f);
        if (grid && !s.back && grid_round_car && s.blend == render::Blend::lerp) {
            put(2, s, q);
            if (sheet <= 0) continue;
            for (render::QuadCorner &c : q.current) c.colour.w = over_the_sheet(std::clamp(c.colour.w, 0.0f, 1.0f), sheet);
            q.previous = q.current;
            if (q.owner) q.owner |= kFrontPiece;
            put(0, s, std::move(q));
            continue;
        }
        put(s.back && has_view ? 1 : 0, s, std::move(q));
    }
    if (!has_mirror) frame.clips[3] = frame.clips[0];
    const float unit = block.width / kAcross;
    for (std::size_t i = 0; i < std::size(lists); ++i)
        for (const auto &[who, pieces] : of_one[i]) between_steps(*lists[i], pieces.quads, pieces.indices, who, unit);
    std::swap(g_before, g_now);

    // the white logo's movie: white to the window's edges, a little of the movie's own edge under it
    const std::uint16_t whole = static_cast<std::uint16_t>(frame.clips.size());
    frame.clips.push_back({{0, 0}, size});
    const std::size_t own = frame.quads.size();
    if (!wide_now() && movie_white_now(g_frame_no)) {
        const float edge = block.width * 0.025f;
        plain(frame.quads, {0, 0}, {block.left + edge, size.y}, {1, 1, 1, 1});
        plain(frame.quads, {block.left + block.width - edge, 0}, size, {1, 1, 1, 1});
        if (block.top > 0) {
            plain(frame.quads, {0, 0}, {size.x, block.top + edge}, {1, 1, 1, 1});
            plain(frame.quads, {0, block.top + block.height - edge}, size, {1, 1, 1, 1});
        }
    }
    const float dot = std::max(1.0f, std::floor(size.y / 270));
    if (!native_photo_busy()) {                         // a photograph has neither
        if (g_cfg.show_fps) small_text(frame.quads, std::to_string(engine_pictures_a_second()), block.left + 8, block.top + 8, dot);
        if (std::chrono::steady_clock::now() < g_saved_until) {
            const std::string word = saved_word();
            small_text(frame.quads, word, block.left + block.width - width_of(word, dot) - 8, block.top + block.height - 9 * dot - 8, dot);
        }
    }
    for (std::size_t i = own; i < frame.quads.size(); ++i) frame.quads[i].clip = whole;
}

} // namespace game

using namespace game;

void HOOK_Render__5ePolyP11TextureInfoi(Ctx &c, void (*)(Ctx &))
{
    const u32 poly = c.r[4].w[0], info = c.r[5].w[0], target = g_drawing.target;
    if (!poly || !info || !target || g_drawing.stage == Stage::none) return;
    const bool flailer = LB(poly + 0x98) != 0, own_mix = LB(poly + 0x96) != 0, scaled = LB(poly + 0x97) != 0 && !own_mix;
    if (own_mix) SB(poly + 0x97, 0);
    const float by_x = scaled ? read_float(target + 0x60) : 1, by_y = scaled ? read_float(target + 0x64) : 1;
    NativeVertex v[4]{};
    for (u32 i = 0; i < 4; ++i) {
        const u32 place = poly + 0x10 + i * 16, uv = poly + 0x50 + i * 12, colour = poly + 0x80 + i * 4;
        float q = read_float(uv + 8);
        if (!(q > 0)) q = 1;
        v[i].x = read_float(place) * by_x, v[i].y = read_float(place + 4) * by_y;
        v[i].s = read_float(uv) / q, v[i].t = read_float(uv + 4) / q, v[i].w = q;
        v[i].r = LB(colour), v[i].g = LB(colour + 1), v[i].b = LB(colour + 2), v[i].a = LB(colour + 3);
    }
    Mix mix;
    const u32 bits = LB(info + 118);
    if (!LB(info + 79)) mix.cut = kShownAbove;          // it is not blended at all
    else if (own_mix) mix = mix_of(LB(poly + 0x90), LB(poly + 0x91), LB(poly + 0x92), LB(poly + 0x93), LB(poly + 0x94));
    else mix = mix_of(bits & 3, bits >> 2 & 3, bits >> 4 & 3, bits >> 6 & 3, LB(info + 119));
    if (!mix.shows) return;
    const float z = read_float(poly + 0x18), most = read_float(target + 0x74);
    const int layer = static_cast<int>(z);
    const float layer_z = flailer && layer >= 0 && layer < 29 ? read_float(var::FlailerLayerToZConversionTable + static_cast<u32>(layer) * 4) : 0;
    const bool behind = layer >= 20 && layer <= 24;
    add(info, v, mix, LB(info + 77) != 0, flailer ? layer_z - most : z, static_cast<int>(!flailer ? z : behind ? layer_z : most - layer_z));
}

void native_notice_saved() { g_saved_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500); }
