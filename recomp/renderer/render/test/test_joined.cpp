// Smooth edges out of the pictures before (Antialiasing::taa): thin things far away stand still and are as much there as they were, and what
// moves, by itself or with the camera, leaves nothing behind it. In the player's view, and once more in the mirror's picture.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <utility>

#include "core/log.h"
#include "picture_tools.h"
#include "test_pictures.h"

namespace {

using core::Vec3;
using core::Vec4;

constexpr double kPicture = 1.0 / 144;                  // seconds from one picture to the next
constexpr int kBefore = 32;                             // pictures that are drawn before the first one that counts

enum OwnModel : std::uint32_t { bars, box, dash };

world::AssetLibrary own_library()
{
    world::AssetLibrary own;
    own.name = "joined";
    world::Texture t;                                   // a fence: one bar in four
    t.name = "bars", t.width = t.height = 64, t.levels = 1, t.alpha = world::AlphaKind::smooth;
    for (int i = 0; i < 64 * 64; ++i) {
        const bool there = i % 64 % 16 < 4 || i / 64 < 4;
        for (const int v : {20, 20, 20, there ? 255 : 0}) t.rgba.push_back(static_cast<std::uint8_t>(v));
    }
    own.textures.push_back(t);
    t.name = "checks", t.alpha = world::AlphaKind::opaque;                    // what a thing that moves is drawn with: it stays as sharp as if it stood
    t.rgba.clear();
    for (int i = 0; i < 64 * 64; ++i) {
        const int v = (i % 64 / 16 + i / 64 / 16) % 2 ? 255 : 90;
        for (const int part : {v, v, v, 255}) t.rgba.push_back(static_cast<std::uint8_t>(part));
    }
    own.textures.push_back(t);
    auto model = [&](const char *name, world::Material m, const std::vector<std::array<Vec3, 4>> &squares, Vec4 colour, core::Vec2 repeats) {
        m.name = name;
        own.materials.push_back(m);
        world::Mesh mesh;
        mesh.name = name;
        world::Submesh s;
        s.material = world::MaterialId{static_cast<std::uint32_t>(own.materials.size() - 1)};
        for (const auto &q : squares) {
            const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
            const float shade = 0.55f + 0.09f * static_cast<float>(first / 4);
            for (int i = 0; i < 4; ++i)
                mesh.vertices.push_back({q[static_cast<std::size_t>(i)], {0, 0, 1}, {colour.x * shade, colour.y * shade, colour.z * shade, colour.w},
                                         {i == 1 || i == 2 ? repeats.x : 0, i >= 2 ? 0 : repeats.y}});
            for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(first + i);
        }
        for (const world::Vertex &v : mesh.vertices) s.bounds.add(v.position);
        s.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size()), s.index_count = static_cast<std::uint32_t>(mesh.indices.size());
        mesh.bounds = s.bounds;
        mesh.submeshes.push_back(s);
        own.meshes.push_back(mesh);
        world::Model made;
        made.name = name, made.bounds = mesh.bounds, made.radius = core::length(mesh.bounds.half_size());
        made.lods.push_back({world::MeshId{static_cast<std::uint32_t>(own.meshes.size() - 1)}, world::kSmallestDrawn, false});
        own.models.push_back(made);
    };
    auto block = [](Vec3 h) {                           // its middle on the ground
        const Vec3 l{-h.x, -h.y, 0}, t2{h.x, h.y, h.z * 2};
        return std::vector<std::array<Vec3, 4>>{{{{l.x, l.y, l.z}, {l.x, t2.y, l.z}, {l.x, t2.y, t2.z}, {l.x, l.y, t2.z}}}, {{{t2.x, l.y, l.z}, {t2.x, t2.y, l.z}, {t2.x, t2.y, t2.z}, {t2.x, l.y, t2.z}}},
                                                {{{l.x, l.y, l.z}, {t2.x, l.y, l.z}, {t2.x, l.y, t2.z}, {l.x, l.y, t2.z}}}, {{{l.x, t2.y, l.z}, {t2.x, t2.y, l.z}, {t2.x, t2.y, t2.z}, {l.x, t2.y, t2.z}}},
                                                {{{l.x, l.y, t2.z}, {t2.x, l.y, t2.z}, {t2.x, t2.y, t2.z}, {l.x, t2.y, t2.z}}}};
    };
    world::Material m;
    m.kind = world::MaterialClass::cutout, m.alpha_cut = 0.376f, m.texture = world::TextureId{0};
    model("bars", m, {{{{0, 0, 0}, {120, 0, 0}, {120, 0, 1.4f}, {0, 0, 1.4f}}}}, {1, 1, 1, 1}, {120, 1});
    m = {};
    m.kind = world::MaterialClass::solid, m.texture = world::TextureId{1};
    model("box", m, block({2.1f, 0.9f, 0.7f}), {1, 0, 0, 1}, {6, 2});
    model("dash", m, block({0.05f, 0.5f, 0.06f}), {1, 0, 0, 1}, {1, 1});
    return own;
}

struct Bench {
    const CardOf &info;
    const generated::Town &town;
    Card card;
    std::unique_ptr<render::Renderer> renderer;
    generated::Loaded loaded;
    world::LibraryId own;
    bool in_mirror = false;             // the window shows the mirror's picture, as large as itself and turned back round

    Bench(const CardOf &which, core::JobPool &jobs, const generated::Town &t) : info(which), town(t), card(which)
    {
        auto made = render::Renderer::create({.api = info.api, .width = kWidth, .height = kHeight, .gpu = info.name, .jobs = &jobs, .checks = true});
        CHECK(made.ok());
        if (!made) return;
        renderer = std::move(*made);
        const auto library = renderer->add_library(own_library());
        CHECK(generated::load(*renderer, town, loaded) && library.ok());
        if (library) own = *library;
    }
    std::string called() const { return info.called() + (in_mirror ? ", the mirror" : ""); }
    std::string picture(const std::string &name) const { return in_mirror ? name + "_mirror" : name; }
    void smooth(render::Antialiasing by, float scale = 1, float sharpness = 0)
    {
        render::RenderSettings s;
        s.ambient_occlusion = render::Quality::off, s.antialiasing = by, s.resolution_scale = scale, s.sharpness = sharpness;
        renderer->set_settings(s);
    }
};

struct Thing {
    OwnModel model = box;
    std::function<core::Affine(double)> at;             // by the number of the picture
    bool cockpit = false;
};
struct Way {                                            // what is seen, by the number of the picture
    std::function<Vec3(double)> eye;
    Vec3 forward{1, 0, -0.03f};
    std::vector<Thing> things;
    bool street = true;
    bool shades = true;                 // the mirror's picture has shades laid on it: it is drawn another way then
};

render::Frame frame_of(const Bench &b, const Way &way, double number, double before)
{
    render::Frame f = generated::frame_at(b.loaded, b.town, 1, kWidth, kHeight, {.cars = false, .mirror = false, .surroundings = false, .effects = false, .hud = false, .fog = false, .person = false});
    f.previous_scene_seconds = f.scene_seconds;         // the trees stand
    for (render::View &v : f.views) {
        v.current.position = way.eye(number), v.previous.position = way.eye(before);
        v.current.forward = v.previous.forward = core::normalize(way.forward);
        v.current.up = v.previous.up = {0, 0, 1};
        if (!way.street) v.scenery.clear();
        for (const Thing &t : way.things) {
            world::Instance i;
            i.id = i.owner = 9000 + f.instances.size();
            i.library = b.own, i.model = world::ModelId{t.model};
            i.current = t.at(number), i.previous = t.at(before);
            if (t.cockpit) i.flags.set(world::InstanceFlag::cockpit);
            else if (t.model == box) i.flags.set(world::InstanceFlag::no_ao);
            v.instances.push_back({static_cast<std::uint32_t>(f.instances.size()), 0});
            f.instances.push_back(i);
        }
    }
    if (!b.in_mirror) return f;
    render::View v = f.views.front();
    v.kind = render::ViewKind::mirror, v.mirrored = true, v.picture_width = kWidth, v.picture_height = kHeight;
    f.views.push_back(v);
    render::Quad q;
    for (std::size_t i = 0; i < 4; ++i) {
        const float x = i % 2 ? 1.0f : 0.0f, y = i / 2 ? 1.0f : 0.0f;
        q.current[i] = {{x * kWidth, y * kHeight}, {1 - x, y}, {1, 1, 1, 1000}};
    }
    q.previous = q.current, q.texture = b.renderer->view_picture(render::ViewKind::mirror);
    f.quads.push_back(q);
    if (way.shades) {                                   // far under the road
        render::GroundShade s;
        s.previous = s.current = core::translation({0, 0, -500}), s.box = {{-1, -1, -1}, {1, 1, 1}};
        f.ground_shades.push_back(s);
    }
    return f;
}

// The pictures `first` to `first + count` of a drive that began long before.
std::vector<core::Image> drive(Bench &b, const Way &way, int count, bool stands = false)
{
    std::vector<core::Image> out;
    for (int n = -kBefore; n < count; ++n) {
        render::Frame f = frame_of(b, way, stands ? 0 : n, stands ? 0 : n - 1);
        f.previous_seconds = 100 + (n - 1) * kPicture, f.seconds = 100 + n * kPicture;
        CHECK(b.renderer->submit(f).ok());
        if (n < 0) {
            CHECK(b.renderer->draw(1) == render::DrawResult::drawn);
            continue;
        }
        auto p = b.renderer->read_picture();            // it is drawn for it
        CHECK(p.ok());
        if (p) out.push_back(std::move(*p));
    }
    return out;
}

struct Box { int x0, y0, x1, y1; };

// How much the way a pixel changes from picture to picture changes: what moves evenly has little of it, what flickers much.
double flicker(const std::vector<core::Image> &p, const Box &in)
{
    double sum = 0;
    std::size_t count = 0;
    for (std::size_t n = 1; n + 1 < p.size(); ++n)
        for (int y = in.y0; y < in.y1; ++y)
            for (int x = in.x0; x < in.x1; ++x) {
                const Vec3 d = colour_at(p[n - 1], x, y) - colour_at(p[n], x, y) * 2 + colour_at(p[n + 1], x, y);
                sum += std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
                count += 3;
            }
    return count ? sum / static_cast<double>(count) : 0;
}
double brightness(const std::vector<core::Image> &p, const Box &in)
{
    double sum = 0;
    std::size_t count = 0;
    for (const core::Image &i : p)
        for (int y = in.y0; y < in.y1; ++y)
            for (int x = in.x0; x < in.x1; ++x, ++count) sum += colour_at(i, x, y).y;
    return count ? sum / static_cast<double>(count) : 0;
}

Way along_the_fence()
{
    Way w;
    w.eye = [](double n) { return Vec3{static_cast<float>(n * 0.21), 0, 1.7f}; };         // not as far as from bar to bar: it would seem to stand
    w.things = {{bars, [](double) { return core::translation({14, 5, 0}); }}};
    return w;
}

void thin_things_stand_still(Bench &b)
{
    const Way way = along_the_fence();
    constexpr Box kFar{340, 330, 640, 380};             // the fence from ten metres on
    b.smooth(render::Antialiasing::off);
    const auto plain = drive(b, way, 12);
    b.smooth(render::Antialiasing::off, 4);             // as much of it as there is
    const bool in_mirror = std::exchange(b.in_mirror, false);                                  // the mirror's picture has no scale
    const auto fine = drive(b, way, 12);
    b.in_mirror = in_mirror;
    b.smooth(render::Antialiasing::taa);
    const auto joined = drive(b, way, 12), still = drive(b, way, 12, true);
    if (plain.empty() || fine.empty() || joined.empty() || still.empty()) return;
    CHECK(core::write_png(file_of(b.picture("joined_fence_before"), b.info.integrated, b.info.api), plain.back()));
    const double a = flicker(plain, kFar), c = flicker(joined, kFar), s = flicker(still, {0, 0, kWidth, kHeight});
    const double light = brightness(fine, kFar), light_joined = brightness(joined, kFar);
    std::printf("%s: a far fence flickers %.2f, joined %.2f; as light as %.1f, joined %.1f; all that stands flickers %.3f\n", b.called().c_str(), a, c, light, light_joined, s);
    CHECK(a > 20 && c < a * 0.4);
    CHECK(std::abs(light - light_joined) < 1.5);
    CHECK(s < 0.6);
    b.card.picture(*b.renderer, b.picture("joined_fence").c_str(), 0);
}

// Pixels that are redder than they should be, and ones that are less red. Not the town's flag, which is over the road.
struct Red { std::size_t more = 0, less = 0, there = 0; };
Red red_of(const core::Image &p, const core::Image &wanted)
{
    Red r;
    for (int y = 330; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            const Vec3 a = colour_at(p, x, y), w = colour_at(wanted, x, y);
            const float by = (a.x - a.y) - (w.x - w.y);
            r.more += by > 40, r.less += by < -40, r.there += w.x - w.y > 80;
        }
    return r;
}

void nothing_trails(Bench &b)
{
    b.smooth(render::Antialiasing::taa);
    const auto eye = [](double n) { return Vec3{static_cast<float>(n * 0.25), 0, 2.2f}; };
    Way crossing, before_us, turning, dashboard;
    crossing.eye = before_us.eye = turning.eye = dashboard.eye = eye;
    crossing.things = {{box, [](double n) { core::Affine a = core::rotation_z(1.2f); a.origin = {16, static_cast<float>(n * 0.3), 0}; return a; }}};       // 43 metres a second across the way
    before_us.shades = false;
    before_us.things = {{box, [](double n) { return core::translation({7 + static_cast<float>(n * 0.25), 0, 0}); }}};
    turning.things = {{box, [](double n) { core::Affine a = core::rotation_z(static_cast<float>(n * 0.02)); a.origin = {9 + static_cast<float>(n * 0.25), 0.4f, 0}; return a; }}};
    dashboard.things = {{dash, [](double n) { return core::translation({0.6f + static_cast<float>(n * 0.25), 0, 1.95f}); }, true}};
    const std::pair<const char *, const Way *> all[] = {{"across", &crossing}, {"before us", &before_us}, {"turning", &turning}, {"a dashboard", &dashboard}};
    for (const auto &[name, way] : all) {
        if (b.in_mirror && way == &dashboard) continue;                                         // it shows none
        const auto moving = drive(b, *way, 1), standing = drive(b, *way, 1, true);
        if (moving.empty() || standing.empty()) return;
        const Red r = red_of(moving.back(), standing.back());
        CHECK(core::write_png(file_of(b.picture(std::string("joined_") + name), b.info.integrated, b.info.api), moving.back()));
        std::printf("%s: %s, joined: of %zu red pixels %zu too many, %zu too few\n", b.called().c_str(), name, r.there, r.more, r.less);
        CHECK(r.there > 2000);
        CHECK(r.more < r.there / 30 && r.less < r.there / 30);
    }
}

// Two or three pictures to a step of the world, as on a fast screen: where a thing was a picture ago lies between two steps, or before both.
void nothing_trails_between_steps(Bench &b)
{
    constexpr double kPictures = 2.4;                   // of a step
    b.smooth(render::Antialiasing::taa);
    Way way;
    way.eye = [](double n) { return Vec3{static_cast<float>(n * 0.25), 0, 2.2f}; };
    way.things = {{box, [](double n) { core::Affine a = core::rotation_z(0.3f + static_cast<float>(n * 0.01)); a.origin = {9 + static_cast<float>(n * 0.25), static_cast<float>(n * 0.1), 0}; return a; }}};
    double given = 1e9;
    for (int n = -kBefore; n <= 0; ++n) {
        const double step = std::ceil(n / kPictures - 1e-9);
        if (step != given) {
            render::Frame f = frame_of(b, way, step * kPictures, (step - 1) * kPictures);
            f.previous_seconds = 100 + (step - 1) * kPictures * kPicture, f.seconds = 100 + step * kPictures * kPicture;
            CHECK(b.renderer->submit(f).ok());
            given = step;
        }
        CHECK(b.renderer->draw(static_cast<float>(n / kPictures - (step - 1))) == render::DrawResult::drawn);
    }
    const auto p = b.renderer->read_picture();
    const auto standing = drive(b, way, 1, true);
    CHECK(p.ok());
    if (!p || standing.empty()) return;
    const Red r = red_of(*p, standing.back());
    CHECK(core::write_png(file_of(b.picture("joined_between_steps"), b.info.integrated, b.info.api), *p));
    std::printf("%s: between steps, joined: of %zu red pixels %zu too many, %zu too few\n", b.called().c_str(), r.there, r.more, r.less);
    CHECK(r.there > 2000 && r.more < r.there / 30 && r.less < r.there / 30);
}

// The first picture from another place has nothing of the place before.
void a_cut_begins_anew(Bench &b)
{
    Way here = along_the_fence(), there = along_the_fence();
    there.eye = [](double) { return Vec3{120, 0, 6}; };
    there.forward = {-0.2f, 1, -0.1f};
    auto first = [&](render::Antialiasing by) {
        b.smooth(by);
        drive(b, here, 1);
        render::Frame f = frame_of(b, there, 0, 0);
        f.previous_seconds = 100 + kPicture, f.seconds = 100 + 2 * kPicture;
        for (render::View &v : f.views) v.cut = true;
        CHECK(b.renderer->submit(f).ok() && b.renderer->draw(1) == render::DrawResult::drawn);
        auto p = b.renderer->read_picture();
        CHECK(p.ok());
        return p ? std::move(*p) : core::Image{};
    };
    const core::Image plain = first(render::Antialiasing::off), joined = first(render::Antialiasing::taa);
    if (plain.rgba.empty() || joined.rgba.empty()) return;
    double sum = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) { const Vec3 d = colour_at(plain, x, y) - colour_at(joined, x, y); sum += std::abs(d.x) + std::abs(d.y) + std::abs(d.z); }
    const double mean = sum / (3.0 * kWidth * kHeight);
    std::printf("%s: the first picture after a cut is %.2f of 255 from one drawn by itself\n", b.called().c_str(), mean);
    CHECK(mean < 3);
}

// A finished picture made sharper by AMD's RCAS, `by` times its most: red, green and blue of 0..1, the four beside each pixel, one amount for all three.
core::Image sharper(const core::Image &p, float by)
{
    core::Image out = p;
    const auto at = [&](int x, int y) { return colour_at(p, std::clamp(x, 0, p.width - 1), std::clamp(y, 0, p.height - 1)) * (1.0f / 255); };
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x) {
            const Vec3 e = at(x, y), n[] = {at(x, y - 1), at(x - 1, y), at(x + 1, y), at(x, y + 1)};
            const auto amount = [&](float Vec3::*part) {
                const auto [low, high] = std::minmax({n[0].*part, n[1].*part, n[2].*part, n[3].*part});
                return std::max(-std::min(low, e.*part) / std::max(4 * high, 1e-6f), (1 - std::max(high, e.*part)) / std::min(4 * low - 4, -1e-6f));
            };
            const float w = std::max(-0.1875f, std::min(std::max({amount(&Vec3::x), amount(&Vec3::y), amount(&Vec3::z)}), 0.0f)) * by;
            const Vec3 c = ((n[0] + n[1] + n[2] + n[3]) * w + e) * (1 / (4 * w + 1));
            const float parts[] = {c.x, c.y, c.z};
            for (std::size_t i = 0; i < 3; ++i)
                out.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(p.width) + static_cast<std::size_t>(x)) * 4 + i] = static_cast<std::uint8_t>(std::clamp(parts[i], 0.0f, 1.0f) * 255 + 0.5f);
        }
    return out;
}

// The sharpness is laid over what is shown and over nothing else: the pictures joined next know nothing of it. By the window's pixels, however
// fine the world is drawn.
void sharpness_is_the_last_step(Bench &b)
{
    const Way way = along_the_fence();
    const auto shown = [&](render::Antialiasing by, float scale, float sharpness) {
        b.smooth(by, scale, sharpness);
        auto p = drive(b, way, 1);
        return p.empty() ? core::Image{} : std::move(p.back());
    };
    for (const float scale : {1.0f, 2.0f}) {
        const core::Image soft = shown(render::Antialiasing::taa, scale, 0);
        if (soft.rgba.empty()) return;
        for (const float by : {0.5f, 0.8f}) {
            const core::Image wanted = sharper(soft, by), got = shown(render::Antialiasing::taa, scale, by);
            if (got.rgba.size() != wanted.rgba.size()) return;
            double off = 0, changed = 0;
            std::size_t far_off = 0;
            for (std::size_t i = 0; i < got.rgba.size(); ++i) {
                const int d = std::abs(got.rgba[i] - wanted.rgba[i]);
                off += d, changed += std::abs(soft.rgba[i] - wanted.rgba[i]), far_off += d > 4;
            }
            const double all = static_cast<double>(got.rgba.size()) * 0.75;
            std::printf("%s: sharpness %.1f at scale %.0f changes %.2f of 255, %.2f from what it should be, %zu numbers far from it\n", b.called().c_str(), by, scale, changed / all, off / all, far_off);
            CHECK(changed / all > 0.3 && off < changed * 0.6 && far_off < got.rgba.size() / 1000);        // (what it is made of here has lost its fractions)
        }
    }
    b.card.picture(*b.renderer, b.picture("joined_sharp").c_str(), 0);
    for (const auto by : {render::Antialiasing::off, render::Antialiasing::smaa}) CHECK(shown(by, 1, 0).rgba == shown(by, 1, 0.8f).rgba);
}

} // namespace

void test_joined(const CardOf &info, core::JobPool &jobs, const generated::Town &town)
{
    const int errors = core::logged_errors();
    Bench b(info, jobs, town);
    if (!b.renderer) return;
    for (const bool in_mirror : {false, true}) {
        b.in_mirror = in_mirror;
        for (const auto part : {thin_things_stand_still, nothing_trails, nothing_trails_between_steps, a_cut_begins_anew, sharpness_is_the_last_step}) part(b);
    }
    CHECK(core::logged_errors() == errors);
}
