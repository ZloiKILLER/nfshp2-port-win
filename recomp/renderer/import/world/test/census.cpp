#include <array>
#include <format>
#include <map>

#include "checks.h"
#include "core/testing.h"
#include "import/common/solid_file.h"
#include "import/common/surface_rule.h"
#include "import/common/test/facing.h"
#include "import/common/texture_file.h"

namespace {

constexpr core::NameHash kSkies[] = {core::name_hash("SKYDOME"), core::name_hash("SKYDOME_ENVMAP")};

const disc::PictureRecord *find(const std::vector<disc::TextureFile> &files, core::NameHash picture)
{
    for (const disc::TextureFile &file : files)
        if (const disc::PictureRecord *record = file.find(picture)) return record;
    return nullptr;
}

} // namespace

void check_surfaces(const core::FileTree &data, core::JobPool &jobs)
{
    std::map<std::string, int> known, unknown;
    int pictures = 0, without_picture = 0;
    Facing facing;
    for (const disc::TrackInfo &track : disc::list_tracks(data)) {
        disc::Loading loading(data, jobs);
        std::vector<disc::TextureFile> files;
        for (const std::string &name : {std::format("TRACKS/TEX{}TRACK.tex", track.number), std::format("TRACKS/TEX{}LOCATION.tex", track.number), std::string("GLOBAL/DYNTEX.tex"),
                                        std::string("GLOBAL/INGAMEB.BUN"), std::string("GLOBAL/GLOBALB.BUN")}) {
            core::Result<disc::TextureFile> file = disc::read_texture_file(loading, name);
            if (!CHECK(file.ok())) return;
            for (const disc::PictureRecord &p : file->pictures) {
                ++pictures;
                if (!p.unknown.empty()) ++unknown[p.name + ": " + p.unknown];
            }
            files.push_back(std::move(*file));
        }
        const auto bytes = loading.file(std::format("TRACKS/TRACKB{}.BUN", track.number));
        const auto solids = disc::read_solids(**bytes);
        if (!CHECK(solids.ok())) return;
        for (const disc::Solid &solid : *solids) {
            const bool sky = solid.hash == kSkies[0] || solid.hash == kSkies[1];
            for (const disc::Part &part : solid.parts) {
                facing.add(part.cone, part.triangles.size(), [&](std::size_t i) { return part.vertices[part.triangles[i]].position; });
                const disc::PictureRecord *p = find(files, part.picture);
                if (!p) {
                    ++without_picture;
                    continue;
                }
                const disc::SurfaceWords words{p->blend, p->see_through, p->layer > 0, part.lit, part.road_shine, part.reflects, sky};
                ++(disc::surface_class(words) ? known : unknown)[disc::describe(words)];
            }
        }
    }
    std::printf("every model part of every track file, placed or not, %d records of pictures, %d parts whose picture is in no file:\n", pictures, without_picture);
    for (const auto &[words, count] : known) std::printf("  %8d %s\n", count, words.c_str());
    for (const auto &[words, count] : unknown) std::printf("  UNKNOWN %d %s\n", count, words.c_str());
    std::printf("  %zu kinds unknown\n", unknown.size());
    CHECK(unknown.empty());
    std::printf("  facing cones: %d of %d parts have a triangle that faces another way\n", facing.wrong, facing.cones);
    CHECK(facing.cones > 5000 && facing.wrong == 0);

    // what no file has is named, not guessed
    int errors = 0;
    using enum disc::BlendWord;
    for (const disc::SurfaceWords &words : std::array<disc::SurfaceWords, 6>{{{subtract, true}, {lerp, false}, {opaque, true}, {.road_shine = true, .reflects = true}, {.blend = add, .see_through = true, .lit = true},
                                                                              {.blend = add, .see_through = true, .sky = true}}}) {
        const auto kind = disc::surface_class(words);
        errors += !kind && kind.error().find(disc::describe(words)) != std::string::npos;
    }
    CHECK(errors == 6);
}
