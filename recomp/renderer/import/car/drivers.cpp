#include "import/drivers.h"

#include <algorithm>
#include <bit>
#include <format>
#include <map>

#include "import/car/car_tables.h"
#include "import/common/chunks.h"
#include "import/common/library_builder.h"
#include "import/common/seen_pixels.h"

namespace disc {
namespace {

constexpr const char *kListFile = "GLOBAL/GLOBALB.BUN", *kPictureFile = "GLOBAL/DRIVTEX.tex";
constexpr const char *kModelFiles[] = {"GLOBAL/CHARACTERSA.geo", "GLOBAL/INGAMEB.BUN"};
constexpr const char *kMotionFiles[] = {"GLOBAL/INGAMEB.BUN", "GLOBAL/PRERACEANIM.BUN"};
constexpr std::uint32_t kPeople = 0x34300, kFigures = 0x34301;
constexpr std::uint32_t kSolids = 0x80034000, kSolid = 0x80034002, kSolidHeader = 0x34003, kBones = 0x34007;
constexpr std::uint32_t kMotion = 0x80034008, kMotionHeader = 0x34009, kTurns = 0x34010, kPlaces = 0x34014;
constexpr std::size_t kPersonBytes = 68, kFigureBytes = 180, kBoneBytes = 96;
constexpr float kSmallest = seen_size_of_pixels(50);        // in an open car

struct FigureRecord {
    std::string name;
    std::array<core::NameHash, 3> models;               // close, moving, still
    core::NameHash clothes, face;                       // the pictures the models name
    std::array<core::NameHash, 16> all_clothes, all_faces;
};

FigureRecord read_figure(Record r)
{
    FigureRecord f;
    f.name = r.text(0, 24);
    for (std::size_t i = 0; i < f.models.size(); ++i) f.models[i] = r.hash(24 + i * 4);
    f.clothes = r.hash(36);
    f.face = r.hash(40);
    for (std::size_t i = 0; i < f.all_clothes.size(); ++i) {
        f.all_clothes[i] = r.hash(52 + i * 4);
        f.all_faces[i] = r.hash(116 + i * 4);
    }
    return f;
}

std::vector<Bone> read_bones(std::span<const std::byte> bytes)
{
    std::vector<Bone> bones;
    for (std::size_t at = 0; at + kBoneBytes <= bytes.size(); at += kBoneBytes) {
        Record r(bytes.subspan(at, kBoneBytes));
        const int parent = bones.empty() ? -1 : r.u8(77);
        bones.push_back({r.text(80, 16), parent, r.vec3(64), r.matrix(0)});
    }
    return bones;
}

// By the solid's name.
std::map<std::uint32_t, std::vector<Bone>> read_all_bones(std::span<const std::byte> file)
{
    std::map<std::uint32_t, std::vector<Bone>> all;
    each_chunk(file, [&](const Chunk &list) {
        if (list.id != kSolids) return;
        each_chunk(list, [&](const Chunk &solid) {
            if (solid.id != kSolid) return;
            core::NameHash name;
            each_chunk(solid, [&](const Chunk &chunk) {
                if (chunk.id == kSolidHeader) name = Record(chunk.aligned(16)).hash(8);
                if (chunk.id == kBones) all[name.value] = read_bones(chunk.aligned(16));
            });
        });
    });
    return all;
}

core::Result<BoneMotion> read_motion(const Chunk &chunk)
{
    BoneMotion m;
    bool good = true;
    each_chunk(chunk, [&](const Chunk &inside) {
        if (inside.id == kMotionHeader) {
            Record r(inside.aligned(16));
            m.name = r.text(8, 24);
            m.frames = r.u16(68);
            m.bones = r.u16(70);
            good = r.good();
        }
        const std::size_t frames = static_cast<std::size_t>(m.frames), turns = frames * static_cast<std::size_t>(m.bones);
        Record r(inside.body);
        if (inside.id == kTurns) {
            constexpr float k = 1.0f / 32767.0f;
            auto part = [&](std::size_t at) { return static_cast<float>(r.s16(at)) * k; };
            for (std::size_t i = 0; i < turns && r.good(); ++i)         // the disc turns the other way round
                m.turns.push_back({-part(i * 8), -part(i * 8 + 2), -part(i * 8 + 4), part(i * 8 + 6)});
        }
        if (inside.id == kPlaces)
            for (std::size_t i = 0; i < frames && r.good(); ++i) m.places.push_back(r.vec3(i * 16));
        good = good && r.good();
    });
    if (!good || m.frames == 0 || m.turns.empty() || m.places.empty()) return core::Error{"motion " + m.name + " cannot be read"};
    return m;
}

core::Affine turned(core::Vec4 q)
{
    return {{1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y + q.w * q.z), 2 * (q.x * q.z - q.w * q.y)},
            {2 * (q.x * q.y - q.w * q.z), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z + q.w * q.x)},
            {2 * (q.x * q.z + q.w * q.y), 2 * (q.y * q.z - q.w * q.x), 1 - 2 * (q.x * q.x + q.y * q.y)},
            {}};
}

// A vertex's two bones and how much it follows the second lie in the lowest bits of its three numbers.
std::vector<world::BoneWeight> bones_of(const Solid &solid)
{
    std::vector<world::BoneWeight> bones;
    for (const Part &part : solid.parts)
        for (const PartVertex &v : part.vertices) {
            auto low = [](float f) { return static_cast<std::uint8_t>(std::bit_cast<std::uint32_t>(f) & 0xff); };
            const std::uint8_t second = low(v.position.z);
            bones.push_back({low(v.position.x), low(v.position.y), second == 1 ? 0.0f : 1.0f - static_cast<float>(second) / 256.0f});
        }
    return bones;
}

// Everything between reading the files and the finished library.
class Maker {
public:
    explicit Maker(Loading &loading) : loading_(loading), builder_(loading, "drivers") {}

    std::string read()
    {
        const auto list = loading_.file(kListFile);
        if (!list) return list.error();
        core::Result<std::vector<LightMaterial>> lights = read_light_materials(**list);
        if (!lights) return lights.error();
        for (const LightMaterial &m : *lights) lights_.push_back(m.hash);
        for (const char *file : {kPictureFile, kListFile})
            if (const auto added = builder_.add_pictures(file); !added) return added.error();
        if (const auto added = builder_.add_light_materials(kListFile); !added) return added.error();
        builder_.use_surface_rule(true);
        for (const char *name : kModelFiles) {
            const auto file = loading_.file(name);
            if (!file) return file.error();
            core::Result<std::vector<Solid>> solids = read_solids(**file);
            if (!solids) return std::format("{}: {}", name, solids.error());
            for (Solid &s : *solids) solids_.emplace(s.hash.value, std::move(s));
            bones_.merge(read_all_bones(**file));
        }
        for (const char *name : kMotionFiles) {
            const auto file = loading_.file(name);
            if (!file) return file.error();
            std::string error;
            each_chunk(**file, [&](const Chunk &chunk) {
                if (chunk.id != kMotion) return;
                core::Result<BoneMotion> motion = read_motion(chunk);
                if (motion) out_.motions.push_back(std::move(*motion));
                else error = motion.error();
            });
            if (!error.empty()) return error;
        }
        return make(**list);
    }

    core::Result<Drivers> finish()
    {
        core::Result<world::AssetLibrary> assets = builder_.finish();
        if (!assets) return core::Error{assets.error()};
        out_.assets = std::move(*assets);
        for (auto &[mesh, bones] : weights_) out_.assets.meshes[mesh.index].bones = std::move(bones);
        return std::move(out_);
    }

private:
    std::string make(std::span<const std::byte> list)
    {
        std::vector<FigureRecord> records;
        std::string error;
        each_chunk(list, [&](const Chunk &chunk) {
            if (chunk.id == kFigures)
                for (std::size_t at = 0; at + kFigureBytes <= chunk.body.size(); at += kFigureBytes)
                    records.push_back(read_figure(Record(chunk.body.subspan(at, kFigureBytes))));
        });
        for (const FigureRecord &f : records) {
            Figure figure{f.name, {model_of(f, 0), bones_[f.models[0].value]}, {model_of(f, 1), bones_[f.models[1].value]}, model_of(f, 2)};
            if (!figure.close.model.valid() || !figure.moving.model.valid() || !figure.still.valid()) return "the figure " + f.name + " lacks a model";
            if (figure.close.bones.empty() || figure.moving.bones.empty()) return "the figure " + f.name + " has no bones";
            out_.figures.push_back(std::move(figure));
        }
        each_chunk(list, [&](const Chunk &chunk) {
            if (chunk.id != kPeople) return;
            for (std::size_t at = 0; at + kPersonBytes <= chunk.body.size(); at += kPersonBytes) {
                Record r(chunk.body.subspan(at, kPersonBytes));
                Person person;
                person.number = r.s32(0);
                person.name = r.text(4, 32);
                const std::string figure = r.text(36, 24);
                const auto record = std::find_if(records.begin(), records.end(), [&](const FigureRecord &f) { return f.name == figure; });
                const std::size_t clothes = r.u32(60), face = r.u32(64);
                if (record == records.end() || clothes >= record->all_clothes.size() || face >= record->all_faces.size()) {
                    error = "the driver " + person.name + " has no figure";
                    return;
                }
                person.figure = static_cast<int>(record - records.begin());
                person.look.textures[static_cast<std::size_t>(world::TextureSlot::skin)].texture = builder_.add_texture(record->all_clothes[clothes]);
                person.look.textures[static_cast<std::size_t>(world::TextureSlot::skin_second)].texture = builder_.add_texture(record->all_faces[face]);
                out_.people.push_back(std::move(person));
            }
        });
        return error;
    }

    world::ModelId model_of(const FigureRecord &figure, std::size_t which)
    {
        const auto at = solids_.find(figure.models[which].value);
        if (at == solids_.end()) return {};
        Solid solid = at->second;
        for (Part &part : solid.parts)                  // as the game does with a light material that is not there
            if (part.light_material.valid() && std::find(lights_.begin(), lights_.end(), part.light_material) == lights_.end())
                part.light_material = kDefaultLightMaterial;
        MeshWish wish;
        wish.keep_file_order = solid.on_bones;
        wish.slot_of = [&](core::NameHash picture) {
            using enum world::TextureSlot;
            return picture == figure.clothes ? skin : picture == figure.face ? skin_second : none;
        };
        world::Model model;
        model.name = solid.name;
        model.hash = solid.hash;
        model.radius = kCarBall;
        model.lods.push_back({builder_.add_mesh(solid, wish), kSmallest});
        model.bounds = solid.bounds;
        if (solid.on_bones) weights_.emplace_back(model.lods.front().mesh, bones_of(solid));
        return builder_.add_model(std::move(model));
    }

    Loading &loading_;
    LibraryBuilder builder_;
    Drivers out_;
    std::vector<core::NameHash> lights_;
    std::map<std::uint32_t, Solid> solids_;
    std::map<std::uint32_t, std::vector<Bone>> bones_;
    std::vector<std::pair<world::MeshId, std::vector<world::BoneWeight>>> weights_;
};

} // namespace

core::Result<Drivers> load_drivers(Loading &loading)
{
    Maker maker(loading);
    if (const std::string error = maker.read(); !error.empty()) return core::Error{"drivers: " + error};
    return maker.finish();
}

std::vector<core::Affine> pose(const std::vector<Bone> &bones, const BoneMotion &motion, float frame)
{
    int number = core::to_int(frame);
    if (number < 0 || number >= motion.frames) number = 0;
    const core::Affine whole = core::translation(motion.places[static_cast<std::size_t>(number)]);
    std::vector<core::Affine> placed;
    placed.reserve(bones.size());
    for (std::size_t b = 0; b < bones.size(); ++b) {
        core::Affine own = turned(motion.turns[b * static_cast<std::size_t>(motion.frames) + static_cast<std::size_t>(number)]);
        own.origin = bones[b].offset;
        placed.push_back((bones[b].parent < 0 ? whole : placed[static_cast<std::size_t>(bones[b].parent)]) * own);
    }
    for (std::size_t b = 0; b < bones.size(); ++b) placed[b] = placed[b] * bones[b].to_bone;
    return placed;
}

} // namespace disc
