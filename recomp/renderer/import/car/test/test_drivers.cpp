// The drivers: a body bent by the game's motion must fit the model without bones, which the artists made of the same body sitting.
#include <algorithm>
#include <cmath>

#include "core/testing.h"
#include "import/car/car_tables.h"
#include "import/drivers.h"

namespace {

core::Aabb bent(const world::Mesh &mesh, const std::vector<core::Affine> &bones)
{
    core::Aabb box;
    for (std::uint32_t i : mesh.indices) {
        const world::BoneWeight &w = mesh.bones[i];
        const core::Vec3 p = mesh.vertices[i].position;
        box.add(core::lerp(bones[w.bone_b].point(p), bones[w.bone_a].point(p), w.weight_a));
    }
    return box;
}

float farthest(core::Vec3 a, core::Vec3 b) { return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)}); }

} // namespace

void test_drivers(disc::Loading &loading)
{
    const auto drivers = disc::load_drivers(loading);
    if (!CHECK(drivers.ok())) {
        std::printf("  %s\n", drivers.error().c_str());
        return;
    }
    const world::AssetLibrary &a = drivers->assets;
    CHECK(drivers->figures.size() == 4 && drivers->people.size() == 10 && drivers->motions.size() == 4);
    for (const disc::Person &p : drivers->people) {
        CHECK(p.figure >= 0 && p.figure < 4);
        CHECK(p.look.textures[static_cast<std::size_t>(world::TextureSlot::skin)].texture.valid());
        CHECK(p.look.textures[static_cast<std::size_t>(world::TextureSlot::skin_second)].texture.valid());
    }
    auto motion = [&](std::string_view name) {
        return std::find_if(drivers->motions.begin(), drivers->motions.end(), [&](const disc::BoneMotion &m) { return m.name == name; });
    };
    for (const disc::BoneMotion &m : drivers->motions) {
        std::printf("motion %s: %d frames of %d bones\n", m.name.c_str(), m.frames, m.bones);
        const std::size_t frames = static_cast<std::size_t>(m.frames);
        CHECK(m.turns.size() == frames * static_cast<std::size_t>(m.bones) && m.places.size() == frames);
        CHECK(std::all_of(m.turns.begin(), m.turns.end(), [](core::Vec4 q) { return core::testing::near(core::dot(q, q), 1, 1e-2); }));
    }
    for (const disc::DriverMove &move : disc::driver_moves()) {
        const auto m = motion(move.motion);
        CHECK(m != drivers->motions.end() && move.first_frame + move.frames <= m->frames);
    }
    const auto steering = motion("DRIVER_ANIM01");
    if (!CHECK(steering != drivers->motions.end())) return;
    for (const disc::Figure &f : drivers->figures) {
        const core::Aabb still = a[a[f.still].lods.front().mesh].bounds;
        for (const disc::BonedModel *boned : {&f.close, &f.moving}) {
            const auto &list = boned->bones;
            CHECK(list.size() == 42 || (boned == &f.moving && f.name == "Female" && list.size() == 41));
            for (std::size_t b = 0; b < list.size(); ++b) CHECK(list[b].parent < static_cast<int>(b) && (b == 0 || list[b].parent >= 0));
            const std::vector<core::Affine> bones = disc::pose(list, *steering, static_cast<float>(disc::kStraightAhead));
            const world::Mesh &mesh = a[a[boned->model].lods.front().mesh];
            if (!CHECK(mesh.bones.size() == mesh.vertices.size() && mesh.keeps_file_order)) continue;
            CHECK(std::all_of(mesh.bones.begin(), mesh.bones.end(), [&](world::BoneWeight w) { return w.bone_a < list.size() && w.bone_b < list.size(); }));
            const core::Aabb box = bent(mesh, bones);
            const float off = std::max(farthest(box.low, still.low), farthest(box.high, still.high));
            std::printf("%-8s %-18s %4d vertices, bent %.2f %.2f %.2f .. %.2f %.2f %.2f, the still model is at most %.3f m off\n", f.name.c_str(), mesh.name.c_str(),
                        static_cast<int>(mesh.vertices.size()), static_cast<double>(box.low.x), static_cast<double>(box.low.y), static_cast<double>(box.low.z),
                        static_cast<double>(box.high.x), static_cast<double>(box.high.y), static_cast<double>(box.high.z), static_cast<double>(off));
            CHECK(off < 0.15f);                         // the artists moved the feet a little
        }
    }
}
