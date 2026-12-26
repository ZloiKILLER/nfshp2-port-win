#include "generated_scene.h"

#include <algorithm>
#include <cmath>

namespace generated {
namespace {

using namespace core;
using world::MaterialClass;

constexpr double kStep = 1.0 / 60;

std::uint32_t mixed(std::uint32_t v)
{
    v ^= v >> 16;
    v *= 0x7feb352dU;
    v ^= v >> 15;
    v *= 0x846ca68bU;
    return v ^ v >> 16;
}
float random01(std::uint32_t a, std::uint32_t b = 0) { return static_cast<float>(mixed(a * 7919 + b * 104729 + 13) & 0xffffff) / 16777215.0f; }

std::uint8_t byte(float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

template <class F>
world::TextureId picture(world::AssetLibrary &a, const char *name, int size, F color, world::Wrap wrap = world::Wrap::repeat)
{
    world::Texture t;
    t.name = name;
    t.width = t.height = size;
    t.wrap_u = t.wrap_v = wrap;
    std::vector<Vec4> level;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) level.push_back(color((static_cast<float>(x) + 0.5f) / static_cast<float>(size), (static_cast<float>(y) + 0.5f) / static_cast<float>(size)));
    t.levels = 0;
    for (int s = size; s > 0; s /= 2) {
        ++t.levels;
        for (const Vec4 &c : level)
            for (float v : {c.x, c.y, c.z, c.w}) {
                t.rgba.push_back(byte(v));
            }
        for (std::size_t i = 3; i < level.size() * 4; i += 4)
            if (level[i / 4].w < 1) t.alpha = world::AlphaKind::smooth;
        std::vector<Vec4> smaller;
        for (int y = 0; y < s / 2; ++y)
            for (int x = 0; x < s / 2; ++x) {
                auto at = [&](int i, int j) { return level[static_cast<std::size_t>((y * 2 + j) * s + x * 2 + i)]; };
                smaller.push_back((at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1)) * 0.25f);
            }
        level = smaller;
    }
    a.textures.push_back(std::move(t));
    return world::TextureId{static_cast<std::uint32_t>(a.textures.size() - 1)};
}

world::MaterialId material(world::AssetLibrary &a, const char *name, MaterialClass kind, world::TextureId texture)
{
    world::Material m;
    m.name = name;
    m.kind = kind;
    m.texture = texture;
    m.writes_depth = !world::is_blended(kind);
    a.materials.push_back(m);
    return world::MaterialId{static_cast<std::uint32_t>(a.materials.size() - 1)};
}

struct Builder {
    world::Mesh mesh;

    void begin(world::MaterialId m)
    {
        world::Submesh s;
        s.material = m;
        s.first_index = static_cast<std::uint32_t>(mesh.indices.size());
        s.first_vertex = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.submeshes.push_back(s);
    }
    void end(world::FacingCone cone = {})
    {
        world::Submesh &s = mesh.submeshes.back();
        s.index_count = static_cast<std::uint32_t>(mesh.indices.size()) - s.first_index;
        s.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size()) - s.first_vertex;
        s.cone = cone;
        for (std::uint32_t i = 0; i < s.vertex_count; ++i) s.bounds.add(mesh.vertices[s.first_vertex + i].position);
        mesh.bounds.join(s.bounds);
    }
    // Corners from the low left one, counter-clockwise from the front.
    void quad(std::array<Vec3, 4> p, Vec2 uv, Vec4 low, Vec4 high)
    {
        const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
        const Vec3 n = normalize(cross(p[1] - p[0], p[3] - p[0]));
        const Vec2 uvs[4] = {{0, uv.y}, {uv.x, uv.y}, {uv.x, 0}, {0, 0}};
        for (std::size_t i = 0; i < 4; ++i) mesh.vertices.push_back({p[i], n, i < 2 ? low : high, uvs[i]});
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(first + i);
    }
    // A shape between a ball and a box. half: its half sizes.
    void blob(Vec3 half, float power, Vec4 colour, int around, int rows)
    {
        const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (int r = 0; r <= rows; ++r)
            for (int i = 0; i <= around; ++i) {
                const float a = 2 * kPi * static_cast<float>(i) / static_cast<float>(around), b = kPi * static_cast<float>(r) / static_cast<float>(rows);
                const Vec3 d{std::sin(b) * std::cos(a), std::sin(b) * std::sin(a), std::cos(b)};
                const float k = std::pow(std::pow(std::abs(d.x), power) + std::pow(std::abs(d.y), power) + std::pow(std::abs(d.z), power), -1 / power);
                const Vec3 q = d * k;
                auto slope = [&](float v, float h) { return std::copysign(std::pow(std::abs(v), power - 1), v) / h; };
                mesh.vertices.push_back({q * half, normalize({slope(q.x, half.x), slope(q.y, half.y), slope(q.z, half.z)}), colour,
                                         {static_cast<float>(i) / static_cast<float>(around) * 2, static_cast<float>(r) / static_cast<float>(rows)}});
            }
        const std::uint32_t row = static_cast<std::uint32_t>(around) + 1;
        for (std::uint32_t r = 0; r < static_cast<std::uint32_t>(rows); ++r)
            for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(around); ++i) {
                const std::uint32_t p = first + r * row + i;
                for (const std::uint32_t k : {p, p + row, p + row + 1, p, p + row + 1, p + 1}) mesh.indices.push_back(k);
            }
    }
};

world::MeshId add(world::AssetLibrary &a, Builder &b, const char *name)
{
    b.mesh.name = name;
    a.meshes.push_back(std::move(b.mesh));
    return world::MeshId{static_cast<std::uint32_t>(a.meshes.size() - 1)};
}

world::ModelId model(world::AssetLibrary &a, const char *name, world::MeshId mesh)
{
    world::Model m;
    m.name = name;
    m.lods.push_back({mesh, world::kSmallestDrawn, false});
    m.bounds = a[mesh].bounds;
    m.radius = length(m.bounds.half_size()) + length(m.bounds.center());
    a.models.push_back(m);
    return world::ModelId{static_cast<std::uint32_t>(a.models.size() - 1)};
}

enum Look : std::uint32_t { house, tower, ground, road, tree, tree_turning, sky, flag, windmill, marking, fence, scenery_models };
enum Part : std::uint32_t { body, windows, wheel, person, cockpit, car_models };

void make_scenery_assets(world::AssetLibrary &a)
{
    a.name = "generated town";
    const auto brick = picture(a, "BRICK", 128, [](float u, float v) {
        const float row = std::floor(v * 16), x = u * 8 + (static_cast<int>(row) % 2 ? 0.5f : 0), fx = x - std::floor(x), fy = v * 16 - row;
        const float shade = 0.75f + 0.25f * random01(static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(std::floor(x)) % 8);
        return fx < 0.06f || fy < 0.1f ? Vec4{0.55f, 0.53f, 0.5f, 1} : Vec4{0.55f * shade, 0.25f * shade, 0.18f * shade, 1};
    });
    const auto windows_ = picture(a, "WINDOWS", 128, [](float u, float v) {
        const float x = u * 4 - std::floor(u * 4), y = v * 4 - std::floor(v * 4);
        const std::uint32_t n = static_cast<std::uint32_t>(u * 4) * 5 + static_cast<std::uint32_t>(v * 4);
        if (x > 0.25f && x < 0.75f && y > 0.2f && y < 0.75f) return random01(n) > 0.6f ? Vec4{0.95f, 0.85f, 0.5f, 1} : Vec4{0.15f, 0.2f, 0.3f, 1};
        return Vec4{0.6f, 0.58f, 0.55f, 1};
    });
    const auto grass = picture(a, "GRASS", 128, [](float u, float v) {
        const float r = random01(static_cast<std::uint32_t>(u * 128), static_cast<std::uint32_t>(v * 128));
        return Vec4{0.2f + 0.1f * r, 0.32f + 0.14f * r, 0.12f, 1};
    });
    // the road's alpha says how much of the sun's shine it takes
    const auto asphalt = picture(a, "ASPHALT", 256, [](float u, float v) {
        const float r = 0.8f + 0.2f * random01(static_cast<std::uint32_t>(u * 256), static_cast<std::uint32_t>(v * 256));
        const bool line = std::abs(u - 0.5f) < 0.01f && v - std::floor(v * 2) / 2 < 0.25f, side = std::abs(u - 0.04f) < 0.01f || std::abs(u - 0.96f) < 0.01f;
        return line || side ? Vec4{0.85f, 0.85f, 0.8f, 0.6f} : Vec4{0.26f * r, 0.26f * r, 0.28f * r, 0.3f + 0.3f * r};
    });
    const auto shine = picture(a, "SHINE", 64, [](float u, float v) {
        const float d = std::max(0.0f, 1 - 2 * std::hypot(u - 0.5f, v - 0.5f));
        return Vec4{d, d * 0.95f, d * 0.8f, 1};
    }, world::Wrap::clamp);
    const auto leaves = picture(a, "LEAVES", 128, [](float u, float v) {
        const float d = std::hypot((u - 0.5f) * 1.1f, (v - 0.4f) * 1.3f), r = random01(static_cast<std::uint32_t>(u * 40), static_cast<std::uint32_t>(v * 40));
        const bool trunk = std::abs(u - 0.5f) < 0.04f && v > 0.6f, leaf = d < 0.48f && r > 0.25f + d * 0.5f;
        return trunk ? Vec4{0.3f, 0.2f, 0.1f, 1} : leaf ? Vec4{0.1f + 0.1f * r, 0.35f + 0.2f * r, 0.1f, 1} : Vec4{0.15f, 0.35f, 0.1f, 0};
    }, world::Wrap::clamp);
    const auto heaven = picture(a, "SKY", 128, [](float u, float v) {
        const float cloud = std::max(0.0f, std::sin(u * 25) * std::sin(v * 13 + u * 7)) * 0.35f;
        return Vec4{0.35f + 0.45f * v + cloud, 0.5f + 0.35f * v + cloud, 0.85f + 0.05f * v + cloud * 0.3f, 1};
    });
    const auto cloth = picture(a, "CLOTH", 64, [](float u, float v) { return (static_cast<int>(u * 4) + static_cast<int>(v * 4)) % 2 ? Vec4{0.9f, 0.1f, 0.1f, 1} : Vec4{0.95f, 0.95f, 0.95f, 1}; });
    const auto wire = picture(a, "WIRE", 64, [](float u, float v) {
        const float x = std::abs(u * 8 - std::floor(u * 8) - 0.5f), y = std::abs(v * 8 - std::floor(v * 8) - 0.5f);
        return Vec4{0.7f, 0.7f, 0.72f, x > 0.38f || y > 0.38f ? 0.9f : 0.05f};
    });

    const auto wall = material(a, "wall", MaterialClass::solid, brick), front = material(a, "front", MaterialClass::solid, windows_), roof = material(a, "roof", MaterialClass::solid, asphalt),
               meadow = material(a, "meadow", MaterialClass::solid, grass), street = material(a, "street", MaterialClass::road, asphalt), leaf = material(a, "leaf", MaterialClass::cutout, leaves),
               sky_material = material(a, "sky", MaterialClass::sky, heaven), glow_material = material(a, "glow", MaterialClass::sky, {}), flag_material = material(a, "flag", MaterialClass::solid, cloth),
               steel = material(a, "steel", MaterialClass::solid, {}), arrow = material(a, "arrow", MaterialClass::decal, {}), fence_material = material(a, "fence", MaterialClass::blend_lerp, wire);
    a.materials[street.index].shine_texture = shine;
    a.materials[street.index].gloss_in_alpha = true;
    a.materials[street.index].light.specular = {1, 1, 1};
    a.materials[street.index].light.shine_power = a.materials[street.index].light.gloss_power = 4;
    a.materials[street.index].light.shine_strength = a.materials[street.index].light.gloss_strength = 1;
    a.materials[leaf.index].alpha_cut = 0.5f;
    a.materials[arrow.index].layer = 1;
    a.materials[glow_material.index].writes_depth = false;
    a.materials[fence_material.index].sorted = true;
    a.materials[flag_material.index].scroll.speed = {0.5f, 0};

    const Vec4 dark{0.55f, 0.55f, 0.6f, 1}, light{1.05f, 1.05f, 1, 1}, sunny{1.3f, 1.25f, 1.1f, 1};
    auto block = [&](const char *name, Vec3 size, world::MaterialId sides) {
        Builder b;
        const float x = size.x / 2, y = size.y / 2, z = size.z;
        auto face = [&](std::array<Vec3, 4> p, world::MaterialId m, float wide, float high, Vec4 low, Vec4 top) {
            b.begin(m);
            b.quad(p, {std::max(1.0f, std::round(wide / 6)), std::max(1.0f, std::round(high / 6))}, low, top);
            b.end({normalize(cross(p[1] - p[0], p[3] - p[0])), 0});
        };
        face({{{-x, -y, 0}, {x, -y, 0}, {x, -y, z}, {-x, -y, z}}}, sides, size.x, z, dark, light);
        face({{{x, y, 0}, {-x, y, 0}, {-x, y, z}, {x, y, z}}}, sides, size.x, z, dark * 0.8f, light * 0.8f);
        face({{{x, -y, 0}, {x, y, 0}, {x, y, z}, {x, -y, z}}}, wall, size.y, z, dark, sunny);
        face({{{-x, y, 0}, {-x, -y, 0}, {-x, -y, z}, {-x, y, z}}}, wall, size.y, z, dark * 0.7f, light * 0.7f);
        face({{{-x, -y, z}, {x, -y, z}, {x, y, z}, {-x, y, z}}}, roof, size.x, size.y, light, light);
        return model(a, name, add(a, b, name));
    };
    block("house", {10, 10, 8}, front);
    block("tower", {12, 12, 34}, front);
    {
        Builder b;
        b.begin(meadow);
        b.quad({{{-20, -20, 0}, {20, -20, 0}, {20, 20, 0}, {-20, 20, 0}}}, {10, 10}, {1, 1, 1, 1}, {1, 1, 1, 1});
        b.end({{0, 0, 1}, 0});
        model(a, "ground", add(a, b, "ground"));
    }
    {
        Builder b;
        b.begin(street);
        b.quad({{{20, -6, 0.02f}, {20, 6, 0.02f}, {-20, 6, 0.02f}, {-20, -6, 0.02f}}}, {1, 4}, {1, 1, 1, 1}, {1, 1, 1, 1});
        b.end({{0, 0, 1}, 0});
        model(a, "road", add(a, b, "road"));
    }
    {
        Builder b;
        b.begin(leaf);
        b.quad({{{-3, 0, 0}, {3, 0, 0}, {3, 0, 7}, {-3, 0, 7}}}, {1, 1}, dark, light);
        b.quad({{{0, -3, 0}, {0, 3, 0}, {0, 3, 7}, {0, -3, 7}}}, {1, 1}, dark, light);
        b.end();
        model(a, "tree", add(a, b, "tree"));
    }
    {
        Builder b;
        b.begin(leaf);
        b.quad({{{0, -4, 0}, {0, 4, 0}, {0, 4, 9}, {0, -4, 9}}}, {1, 1}, dark, light);
        b.end();
        const auto m = model(a, "turning tree", add(a, b, "turning tree"));
        a.models[m.index].lods[0].faces_camera = true;
    }
    {
        Builder b;                      // a dome, seen from inside; over its top a glow that fades out to the sides, and comes first in the mesh
        constexpr int kAround = 24;
        b.begin(glow_material);
        for (int i = 0; i < kAround; ++i) {
            const float p = 2 * kPi * static_cast<float>(i) / kAround, q = 2 * kPi * static_cast<float>(i + 1) / kAround;
            const Vec3 p1{std::cos(p) * 700, std::sin(p) * 700, 500}, q1{std::cos(q) * 700, std::sin(q) * 700, 500}, top{0, 0, 700};
            b.quad({p1, q1, top, top}, {1, 1}, {1, 0.5f, 0.2f, 0}, {1, 0.5f, 0.2f, 0.5f});
        }
        b.end();
        b.begin(sky_material);
        for (int i = 0; i < kAround; ++i) {
            const float p = 2 * kPi * static_cast<float>(i) / kAround, q = 2 * kPi * static_cast<float>(i + 1) / kAround;
            const Vec3 p0{std::cos(p) * 900, std::sin(p) * 900, -60}, q0{std::cos(q) * 900, std::sin(q) * 900, -60}, p1{std::cos(p) * 700, std::sin(p) * 700, 500}, q1{std::cos(q) * 700, std::sin(q) * 700, 500}, top{0, 0, 700};
            b.quad({p0, q0, q1, p1}, {0.25f, 1}, {1, 1, 1, 1}, {1, 1, 1, 1});
            b.quad({p1, q1, top, top}, {0.25f, 0.05f}, {1, 1, 1, 1}, {0.9f, 0.9f, 1, 1});
        }
        b.end();
        model(a, "sky", add(a, b, "sky"));
    }
    {
        std::vector<world::MeshId> pages;
        for (int page = 0; page < 4; ++page) {
            Builder b;
            b.begin(flag_material);
            for (int i = 0; i < 6; ++i) {
                auto y = [&](int k) { return 0.3f * std::sin(static_cast<float>(k) + static_cast<float>(page) * kPi / 2) * static_cast<float>(k) / 6; };
                const float x0 = static_cast<float>(i) * 0.5f, x1 = x0 + 0.5f;
                b.quad({{{x0, y(i), 6}, {x1, y(i + 1), 6}, {x1, y(i + 1), 8}, {x0, y(i), 8}}}, {0.3f, 1}, light, sunny);
            }
            b.end();
            pages.push_back(add(a, b, "flag"));
        }
        const auto m = model(a, "flag", pages[0]);
        a.models[m.index].flip_book = {pages, 8};
    }
    {
        Builder b;
        b.begin(steel);
        for (int i = 0; i < 4; ++i) {
            const Affine turn = rotation_y(kPi / 2 * static_cast<float>(i));
            std::array<Vec3, 4> p{Vec3{0.2f, 0, -0.4f}, Vec3{6, 0, -0.6f}, Vec3{6, 0, 0.6f}, Vec3{0.2f, 0, 0.4f}};
            for (Vec3 &v : p) v = turn.point(v);
            b.quad(p, {1, 1}, {0.8f, 0.8f, 0.85f, 1}, {1, 1, 1, 1});
        }
        b.end();
        const auto m = model(a, "windmill", add(a, b, "windmill"));
        for (int i = 0; i < 60; ++i) a.models[m.index].motion.frames.push_back(rotation_y(2 * kPi * static_cast<float>(i) / 60));
        a.models[m.index].motion.frames_per_second = 20;
    }
    {
        Builder b;                      // an arrow painted on the road, exactly in its plane
        b.begin(arrow);
        b.quad({{{-3, -0.3f, 0.02f}, {1, -0.3f, 0.02f}, {1, 0.3f, 0.02f}, {-3, 0.3f, 0.02f}}}, {1, 1}, {1.6f, 1.6f, 0.4f, 0.9f}, {1.6f, 1.6f, 0.4f, 0.9f});
        b.end();
        model(a, "marking", add(a, b, "marking"));
    }
    {
        Builder b;
        b.begin(fence_material);
        b.quad({{{-5, 0, 0}, {5, 0, 0}, {5, 0, 2}, {-5, 0, 2}}}, {4, 1}, light, light);
        b.end();
        model(a, "fence", add(a, b, "fence"));
    }
}

void make_car_assets(world::AssetLibrary &a)
{
    a.name = "generated car";
    const auto skin = picture(a, "SKIN", 128, [](float u, float v) {
        const bool stripe = std::abs(u - std::floor(u * 2) / 2 - 0.25f) < 0.03f;
        return stripe ? Vec4{0.95f, 0.95f, 0.95f, 0.45f} : Vec4{0.65f, 0.08f, 0.06f + 0.05f * v, 0.5f};
    });
    picture(a, "SKIN2", 64, [](float, float) { return Vec4{0.1f, 0.25f, 0.6f, 0.5f}; });
    const auto pane = picture(a, "PANE", 32, [](float, float) { return Vec4{0.05f, 0.07f, 0.08f, 0.55f}; });
    const auto rubber = picture(a, "TYRE", 64, [](float, float v) { return v > 0.35f && v < 0.65f ? Vec4{0.1f, 0.1f, 0.1f, 1} : Vec4{0.6f, 0.6f, 0.65f, 1}; });
    picture(a, "SMOKE", 64, [](float u, float v) {
        const float d = std::max(0.0f, 1 - 2 * std::hypot(u - 0.5f, v - 0.5f));
        return Vec4{0.9f, 0.9f, 0.92f, d * d * (0.7f + 0.3f * random01(static_cast<std::uint32_t>(u * 16), static_cast<std::uint32_t>(v * 16)))};
    }, world::Wrap::clamp);
    picture(a, "GLOW", 64, [](float u, float v) {
        const float d = std::max(0.0f, 1 - 2 * std::hypot(u - 0.5f, v - 0.5f));
        return Vec4{1, 0.95f, 0.8f, d * d};
    }, world::Wrap::clamp);

    const auto paint = material(a, "paint", MaterialClass::paint, skin), glass = material(a, "glass", MaterialClass::glass, pane), tyre = material(a, "tyre", MaterialClass::paint, rubber),
               cloth = material(a, "cloth", MaterialClass::lit, {});
    for (const auto m : {paint, glass}) {
        world::Material &p = a.materials[m.index];
        p.gloss_in_alpha = m == paint;
        p.light.specular = {0.9f, 0.9f, 0.9f};
        p.light.shine_power = 12;
        p.light.shine_strength = 0.8f;
        p.light.gloss_power = 4;
        p.light.gloss_strength = 1;
        p.light.gloss_low = 0.5f;
        p.light.gloss_high = 1;
    }
    a.materials[glass.index].light.reflection_low = 0.4f;           // no gloss map: the material's own strength, as real windows
    a.materials[glass.index].light.reflection_high = 0.26f;         // and tyres have it
    a.materials[tyre.index].light.reflection_low = 0.05f;
    a.materials[paint.index].slot = world::TextureSlot::skin;
    const Vec4 white{1, 1, 1, 1};
    {
        Builder b;
        b.begin(paint);
        b.blob({2.1f, 0.9f, 0.42f}, 4, white, 40, 20);
        b.end();
        model(a, "body", add(a, b, "body"));
    }
    {
        Builder b;
        b.begin(glass);
        b.blob({1.0f, 0.72f, 0.38f}, 3, white, 32, 16);
        b.end();
        model(a, "windows", add(a, b, "windows"));
    }
    {
        Builder b;                      // it turns about its y
        b.begin(tyre);
        b.blob({0.33f, 0.13f, 0.33f}, 5, white, 24, 12);
        b.end();
        model(a, "wheel", add(a, b, "wheel"));
    }
    {
        Builder b;                      // hangs on two bones: the hips and the head
        b.begin(cloth);
        b.blob({0.25f, 0.2f, 0.9f}, 2, {0.9f, 0.6f, 0.2f, 1}, 16, 16);
        b.end();
        for (const world::Vertex &v : b.mesh.vertices) b.mesh.bones.push_back({0, 1, std::clamp(0.5f - v.position.z / 1.8f, 0.0f, 1.0f)});
        model(a, "person", add(a, b, "person"));
    }
    {
        Builder b;
        b.begin(cloth);
        b.quad({{{0.9f, 0.7f, -0.45f}, {0.9f, -0.7f, -0.45f}, {0.9f, -0.7f, -0.22f}, {0.9f, 0.7f, -0.22f}}}, {1, 1}, {0.2f, 0.2f, 0.22f, 1}, {0.5f, 0.5f, 0.55f, 1});
        b.end();
        model(a, "cockpit", add(a, b, "cockpit"));
    }
}

} // namespace

Town make_town()
{
    Town t;
    make_scenery_assets(t.scenery_assets);
    make_car_assets(t.car_assets);
    auto put = [&](Look what, Vec3 at, float turn = 0) {
        world::Instance i;
        i.id = i.owner = t.scenery.size() + 1;
        i.model = world::ModelId{what};
        i.current = rotation_z(turn);
        i.current.origin = at;
        i.previous = i.current;
        t.scenery.push_back(i);
        t.lods.push_back(0);
    };
    for (int x = -4; x < 26; ++x)
        for (int y = -7; y <= 7; ++y) put(ground, {static_cast<float>(x) * 40, static_cast<float>(y) * 40, 0});
    for (int x = -4; x < 26; ++x) put(road, {static_cast<float>(x) * 40, 0, 0});
    for (int i = -10; i < 64; ++i)
        for (int row = 0; row < 8; ++row)
            for (const int side : {-1, 1}) {
                const std::uint32_t n = static_cast<std::uint32_t>((i + 10) * 32 + row * 2 + (side > 0 ? 1 : 0));
                if (random01(n, 1) < 0.15f) continue;
                put(random01(n, 2) < 0.25f ? tower : house, {static_cast<float>(i) * 16 + 3 * random01(n, 3), static_cast<float>(side) * (18 + static_cast<float>(row) * 18 + 3 * random01(n, 4)), 0},
                    static_cast<float>(mixed(n) % 4) * kPi / 2);
            }
    for (int i = -8; i < 60; ++i) put(i % 3 == 0 ? tree_turning : tree, {static_cast<float>(i) * 17, i % 2 ? 9.5f : -9.5f, 0}, static_cast<float>(i));
    for (int i = 0; i < 20; ++i) put(marking, {static_cast<float>(i) * 25, i % 2 ? 3.0f : -3.0f, 0});
    for (int i = 0; i < 12; ++i) put(fence, {static_cast<float>(i) * 40 + 20, 8, 0});
    for (int i = 0; i < 8; ++i) put(flag, {static_cast<float>(i) * 30 + 12, -7.5f, 0});
    put(windmill, {60, 14, 16}, kPi / 2);
    return t;
}

bool load(render::Renderer &renderer, const Town &town, Loaded &out)
{
    const auto scenery = renderer.add_library(town.scenery_assets), car = renderer.add_library(town.car_assets);
    if (!scenery || !car) return false;
    out.scenery_library = *scenery;
    out.car_library = *car;
    const auto placed = renderer.add_scenery(out.scenery_library, town.scenery);
    const auto dent = renderer.add_dynamic_mesh(out.car_library, town.car_assets.models[body].lods[0].mesh);
    const auto movie = renderer.add_picture(64, 32);
    if (!placed || !dent || !movie) return false;
    out.scenery = *placed;
    out.dent = *dent;
    out.movie = *movie;
    return true;
}

world::Camera camera_at(double seconds)
{
    world::Camera c;
    const float x = static_cast<float>(seconds) * 30;
    c.position = {x, -1.5f + 1.5f * std::sin(static_cast<float>(seconds) * 0.7f), 2.4f};
    c.forward = normalize({1, 0.08f * std::sin(static_cast<float>(seconds) * 0.9f), -0.12f});
    c.fov_y = 0.95f;
    c.near_distance = 0.4f;
    c.far_distance = 2000;
    return c;
}

render::Frame frame_at(const Loaded &loaded, const Town &town, double seconds, int width, int height, const Choice &choice)
{
    render::Frame f;
    f.seconds = f.scene_seconds = seconds;
    f.previous_seconds = f.previous_scene_seconds = seconds - kStep;
    f.scenery = loaded.scenery;
    const double before = seconds - kStep;

    world::LightRig rig;
    rig.lights[0] = {normalize({0.4f, 0.5f, 0.75f}), {0.95f, 0.9f, 0.8f}};
    rig.lights[1] = {normalize({-0.7f, -0.4f, 0.4f}), {0.15f, 0.18f, 0.25f}};
    rig.lights[2] = {{0, 0, 1}, {0.1f, 0.1f, 0.12f}};
    rig.ambient = {0.35f, 0.36f, 0.42f};
    f.light_rigs.push_back(rig);
    world::InstanceLook look;
    look.textures[static_cast<std::size_t>(world::TextureSlot::skin)] = {loaded.car_library, world::TextureId{1}};
    f.looks.push_back(look);

    auto put = [&](world::LibraryId library, std::uint32_t model, const Affine &was, const Affine &is, world::InstanceFlags flags, std::uint64_t owner) -> world::Instance & {
        world::Instance i;
        i.id = f.instances.size() + 100;
        i.owner = owner;
        i.library = library;
        i.model = world::ModelId{model};
        i.previous = was;
        i.current = is;
        i.flags = flags;
        i.light = 0;
        f.instances.push_back(i);
        return f.instances.back();
    };
    const world::Camera now = camera_at(seconds), was = camera_at(before);
    put(loaded.scenery_library, sky, translation({was.position.x, was.position.y, 0}), translation({now.position.x, now.position.y, 0}), {}, 1);

    using F = world::InstanceFlag;
    struct Car {
        float ahead, y, turn;
    };
    const Car cars[] = {{8, 0, 0.12f}, {17, 3.2f, -0.05f}, {30, -3, 0}, {55, 2.5f, 0.02f}, {-14, 1, 0.05f}};      // the last one behind, for the mirror
    auto place = [&](const Car &c, double t) {
        Affine a = rotation_z(c.turn + 0.03f * std::sin(static_cast<float>(t)));
        a.origin = {static_cast<float>(t) * 30 + c.ahead, c.y, 0.62f};
        return a;
    };
    std::vector<Affine> places;
    if (choice.cars) {
        std::uint64_t owner = 10;
        for (const Car &c : cars) {
            const Affine a0 = place(c, before), a1 = place(c, seconds);
            places.push_back(a1);
            ++owner;
            const world::InstanceFlags flags = world::InstanceFlags(F::car) | F::casts_shadow | F::no_ao;
            world::Instance &b = put(loaded.car_library, body, a0, a1, flags, owner);
            if (owner == 11) b.dynamic_mesh = loaded.dent;
            if (owner % 2 == 0) b.look = 0;
            put(loaded.car_library, windows, a0 * translation({-0.2f, 0, 0.5f}), a1 * translation({-0.2f, 0, 0.5f}), flags, owner);
            for (const Vec3 w : {Vec3{1.3f, 0.82f, -0.28f}, Vec3{1.3f, -0.82f, -0.28f}, Vec3{-1.3f, 0.82f, -0.28f}, Vec3{-1.3f, -0.82f, -0.28f}}) {
                world::Instance &i = put(loaded.car_library, wheel, a0 * translation(w), a1 * translation(w), flags, owner);
                i.previous_spin = static_cast<float>(before) * 90;
                i.current_spin = static_cast<float>(seconds) * 90;
            }
            render::Shadow s;
            s.owner = owner;
            s.previous = a0;
            s.current = a1;
            s.bounds = {{-2.1f, -0.95f, -0.62f}, {2.1f, 0.95f, 0.9f}};
            s.light = a1.origin + Vec3{12, 14, 22};
            s.strength = 0.5f;
            if (choice.lamps) {
                s.strength = 0;
                s.roofed = 1;
                for (const Vec3 over : {Vec3{3, 2, 4}, Vec3{-5, -2, 4.5f}, Vec3{9, 2, 4.5f}}) s.lamps[s.lamp_count++].position = a1.origin + over;
            }
            f.shadows.push_back(s);
        }
    }
    if (choice.person) {
        Affine a = translation({static_cast<float>(seconds) * 30 + 12, -5, 0.95f});
        const float sway = 0.5f * std::sin(static_cast<float>(seconds) * 5);
        world::Instance &i = put(loaded.car_library, person, a, a, F::casts_shadow, 40);
        i.first_bone = static_cast<std::uint32_t>(f.bones.size());
        f.bones.push_back({});
        Affine head = rotation_y(sway);
        f.bones.push_back({head, head});
    }

    std::vector<render::VisibleInstance> all;
    for (std::uint32_t i = 0; i < town.scenery.size(); ++i) all.push_back({i, 0});
    auto movers = [&](bool with_cars) {
        std::vector<render::VisibleInstance> out;
        for (std::uint32_t i = 0; i < f.instances.size(); ++i)
            if (with_cars || !f.instances[i].flags.has(F::car)) out.push_back({i, 0});
        return out;
    };
    if (choice.surroundings && !places.empty()) {
        const Affine &c = places[0];
        const struct {
            render::ReflectionFace face;
            Vec3 forward, up;
        } faces[] = {{render::ReflectionFace::forward, c.x, c.z}, {render::ReflectionFace::right, -c.y, c.z}, {render::ReflectionFace::back, -c.x, c.z},
                     {render::ReflectionFace::left, c.y, c.z}, {render::ReflectionFace::up, c.z, -c.x}, {render::ReflectionFace::down, -c.z, c.x}};
        for (const auto &face : faces) {
            render::View v;
            v.kind = render::ViewKind::reflection_face;
            v.face = face.face;
            v.current.position = c.origin + Vec3{0, 0, 0.5f};
            v.current.forward = face.forward;
            v.current.up = face.up;
            v.current.fov_y = kPi / 2;
            v.current.far_distance = 2000;
            v.previous = v.current;
            v.scenery = all;
            v.instances = movers(false);
            v.draws_effects = false;
            v.light = 0;
            f.views.push_back(v);
        }
    }
    if (choice.mirror) {
        render::View v;
        v.kind = render::ViewKind::mirror;
        v.previous = was;
        v.current = now;
        for (world::Camera *c : {&v.previous, &v.current}) {
            c->forward = {-1, 0, 0};
            c->position = c->position + Vec3{8, 0, 0};
            c->fov_y = 0.5f;
        }
        v.mirrored = true;
        v.picture_width = width / 4;
        v.picture_height = height / 10;
        v.scenery = all;
        v.instances = movers(true);
        v.light = 0;
        f.views.push_back(v);
    }
    for (int p = 0; p < choice.players; ++p) {
        render::View v;
        v.kind = p == 0 ? render::ViewKind::main : render::ViewKind::player_two;
        v.player = static_cast<std::uint8_t>(p);
        v.previous = was;
        v.current = now;
        if (p == 1)
            for (world::Camera *c : {&v.previous, &v.current}) {
                c->position = c->position + Vec3{22, 1, 1.5f};
                c->forward = normalize({-1, 0.1f, -0.1f});
            }
        if (choice.players == 2) {
            v.place = {{0, 0.5f * static_cast<float>(p)}, {1, 0.5f + 0.5f * static_cast<float>(p)}};
            v.previous.share = v.current.share = 0.5f;
        }
        v.scenery = all;
        v.instances = movers(true);
        v.light = 0;
        if (choice.fog) v.fog = {{0.72f, 0.78f, 0.86f}, 0.85f, 20, 900, 1.3f};
        f.views.push_back(v);
    }

    if (choice.effects) {
        render::ParticleBatch smoke;
        smoke.texture = {loaded.car_library, world::TextureId{4}};
        smoke.soft_depth = 0.6f;
        smoke.order = 5;
        for (std::uint32_t i = 0; i < 40; ++i) {
            render::Particle p;
            const float age = random01(i, 9);
            p.position = p.previous_position = {static_cast<float>(seconds) * 30 + 12 - age * 7, 3.2f + (random01(i, 7) - 0.5f) * (0.5f + age), 0.3f + age * 1.2f};
            p.size = p.previous_size = {0.8f + age * 1.5f, 0.8f + age * 1.5f};
            p.angle = p.previous_angle = random01(i, 5) * 6;
            p.colour = p.previous_colour = {1, 1, 1, 0.45f * (1 - age)};
            smoke.particles.push_back(p);
        }
        f.particles.push_back(smoke);
        render::ParticleBatch sparks;
        sparks.texture = {loaded.car_library, world::TextureId{5}};
        sparks.blend = render::Blend::add;
        sparks.order = 6;
        for (std::uint32_t i = 0; i < 30; ++i) {
            render::Particle p;
            const Vec3 d = normalize({random01(i, 1) - 0.8f, random01(i, 2) - 0.5f, random01(i, 3)});
            p.position = p.previous_position = Vec3{static_cast<float>(seconds) * 30 + 28, -4, 0.2f} + d * (random01(i, 4) * 2);
            p.size = p.previous_size = {0.05f, 0.4f};
            p.along = d;
            p.colour = p.previous_colour = {2, 1.4f, 0.6f, 1};
            sparks.particles.push_back(p);
        }
        f.particles.push_back(sparks);
        render::WorldTriangles skid;
        skid.depth_bias = 0.02f;
        skid.order = -1;
        for (int i = 0; i <= 20; ++i)
            for (const float side : {-0.12f, 0.12f}) {
                const Vec3 p{static_cast<float>(seconds) * 30 + 7 - static_cast<float>(i) * 0.4f, -0.8f + side + 0.5f * std::sin(static_cast<float>(i) * 0.2f), 0.03f};
                skid.vertices.push_back({p, p, {0.02f, 0.02f, 0.02f, 0.7f}, {}});
            }
        for (std::uint32_t i = 0; i < 20; ++i)
            for (const std::uint32_t k : {0u, 1u, 2u, 2u, 1u, 3u}) skid.indices.push_back(i * 2 + k);
        f.world_triangles.push_back(skid);
        f.sun.position = now.position + normalize({1, 0.25f, 0.3f}) * 800;
        f.sun.library = loaded.car_library;
        world::SunLayer s;
        s.texture = world::TextureId{5};
        s.size = {0.35f, 0.35f};
        f.sun.layers.push_back(s);
    }
    if (choice.hud) {
        const float w = static_cast<float>(width), h = static_cast<float>(height);
        auto quad = [&](render::Rect at, world::TextureRef texture, Vec4 colour, bool turned_u = false) {
            render::Quad q;
            q.owner = f.quads.size();
            const float u0 = turned_u ? 1.0f : 0.0f;
            q.current = {render::QuadCorner{at.low, {u0, 0}, colour}, render::QuadCorner{{at.high.x, at.low.y}, {1 - u0, 0}, colour}, render::QuadCorner{{at.low.x, at.high.y}, {u0, 1}, colour},
                         render::QuadCorner{at.high, {1 - u0, 1}, colour}};
            q.previous = q.current;
            q.texture = texture;
            f.quads.push_back(q);
        };
        quad({{w * 0.03f, h * 0.8f}, {w * 0.25f, h * 0.95f}}, {}, {0, 0, 0, 0.5f});
        quad({{w * 0.04f, h * 0.82f}, {w * 0.04f + h * 0.11f, h * 0.93f}}, {loaded.car_library, world::TextureId{0}}, {1, 1, 1, 1});
        quad({{w * 0.8f, h * 0.05f}, {w * 0.95f, h * 0.15f}}, loaded.movie, {1, 1, 1, 1});
        f.clips.push_back({{w * 0.8f, h * 0.8f}, {w * 0.9f, h * 0.95f}});
        quad({{w * 0.75f, h * 0.75f}, {w * 0.97f, h * 0.97f}}, {}, {0.2f, 1.2f, 0.3f, 0.6f});
        f.quads.back().clip = 1;
        if (choice.mirror) quad({{w * 0.375f, h * 0.02f}, {w * 0.625f, h * 0.12f}}, {world::LibraryId{0xfffffffe}, world::TextureId{static_cast<std::uint32_t>(render::ViewKind::mirror)}}, {1, 1, 1, 1});
    }
    return f;
}

} // namespace generated
