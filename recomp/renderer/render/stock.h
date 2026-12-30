// Everything that lies on the card from load on: libraries, sceneries, meshes that change, pictures that change. Things are shared: what
// is removed goes when the last picture that draws it is done. add_* and remove_*: any thread.
#pragma once
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "core/jobs.h"
#include "render/frame.h"
#include "render/records.h"
#include "render/card/card.h"
#include "render/card/geometry_store.h"
#include "render/card/table.h"
#include "render/pipes.h"
#include "world/assets.h"
#include "world/surface_ranks.h"

namespace render {

struct StockMaterial {
    Pipe pipe = Pipe::solid;
    bool blended = false, sky = false;
    std::uint32_t texture = TextureTable::kWhite;       // slots of the table
    std::uint32_t shine_texture = TextureTable::kBlack;
    std::vector<std::uint32_t> pictures;
    float pictures_per_second = 0;
    bool pictures_in_real_time = false;                 // world::Material's, and this
    int in_between = 1;
    world::TextureSlot slot = world::TextureSlot::none;
    bool takes_paint = false;                           // an instance's look may give it other paint
    std::uint32_t surface = 0;
    world::LightSource light_source = world::LightSource::none;             // of its own picture
    std::uint32_t flags = 0;                            // of Candidate, without the slide
    bool tests_depth = true, writes_depth = true, sorted = false;
    int order = 0;
    world::TextureScroll scroll;
    bool scrolls() const { return scroll.speed.x != 0 || scroll.speed.y != 0; }
};

struct StockSubmesh {
    std::uint32_t material = 0;
    Vec3 center;
    float radius = 0;
    std::uint32_t first_index = 0, index_count = 0;     // of its mesh's
};

struct StockMesh {
    std::uint32_t chunk = 0;
    std::uint32_t first_vertex = 0, vertex_count = 0;
    std::uint32_t first_index = 0, index_count = 0;     // of all its submeshes
    std::uint32_t first_submesh = 0;                    // in the card's table
    std::vector<StockSubmesh> submeshes;
    bool has_bones = false;
    std::uint32_t first_weight = 0;
};

struct StockModel {
    struct Lod {
        std::uint32_t mesh = 0;
        bool faces_camera = false;
        std::uint32_t first_rank = 0;                   // of world::SurfaceRanks, counted from the instance's first: how many submeshes the LODs before have
    };
    std::vector<Lod> lods;
    std::uint32_t most_submeshes = 0;                   // of any LOD
    world::FlipBook flip_book;
    bool is_cloth = false;                              // the pages differ in where the corners are alone: a page can be on its way to the next
    world::RigidMotion motion;
    bool lives() const { return !flip_book.meshes.empty() || !motion.frames.empty(); }
};

class Stock;

struct StockLibrary {
    explicit StockLibrary(Stock &owner) : stock(owner) {}
    ~StockLibrary();
    StockLibrary(const StockLibrary &) = delete;
    StockLibrary &operator=(const StockLibrary &) = delete;

    Stock &stock;
    std::string name;
    std::vector<std::uint32_t> textures;                // slots
    std::vector<world::LightSource> light_sources;      // of the textures
    std::vector<StockMaterial> materials;
    std::vector<StockMesh> meshes;
    std::vector<StockModel> models;
    std::vector<std::uint32_t> cloths;                  // of `models`
    bool has_geometry = false;
    GeometryPlace geometry;
    std::uint32_t first_submesh = 0, submesh_count = 0, first_surface = 0, surface_count = 0, first_weight = 0, weight_count = 0;
};

struct StockScenery {
    explicit StockScenery(Stock &owner) : stock(owner) {}
    ~StockScenery();
    StockScenery(const StockScenery &) = delete;
    StockScenery &operator=(const StockScenery &) = delete;

    Stock &stock;
    std::shared_ptr<const StockLibrary> library;
    std::vector<world::Instance> instances;
    std::vector<std::uint32_t> first_mark;              // by instance: where the marks of its submeshes begin
    std::uint32_t mark_count = 0;
    std::uint32_t first_object = 0;                     // in the card's table, one an instance
    world::SurfaceRanks ranks;
    // By submesh; null: all 0.
    const std::uint8_t *ranks_of(std::uint32_t instance, const StockModel::Lod &lod) const
    {
        return ranks.first.empty() || ranks.first[instance] == world::kNone ? nullptr : &ranks.ranks[ranks.first[instance] + lod.first_rank];
    }
};

struct StockDynamicMesh {
    explicit StockDynamicMesh(Stock &owner) : stock(owner) {}
    ~StockDynamicMesh();
    StockDynamicMesh(const StockDynamicMesh &) = delete;
    StockDynamicMesh &operator=(const StockDynamicMesh &) = delete;

    Stock &stock;
    std::shared_ptr<const StockLibrary> library;        // of its materials
    StockMesh mesh;
    bool has_geometry = false;
    GeometryPlace geometry;
};

struct StockPicture {
    StockPicture(TextureTable &t, std::shared_ptr<Image> i, std::uint32_t s) : table(t), image(std::move(i)), slot(s) {}
    ~StockPicture() { table.remove(slot); }
    StockPicture(const StockPicture &) = delete;
    StockPicture &operator=(const StockPicture &) = delete;
    TextureTable &table;
    std::shared_ptr<Image> image;
    std::uint32_t slot;
};

// The pictures of views (Renderer::view_picture) are named by a library no import ever gets.
inline constexpr world::LibraryId kViewPictures{0xfffffffeu};

struct Shelf {                          // what there is at one moment
    std::vector<std::shared_ptr<const StockLibrary>> libraries;
    std::vector<std::shared_ptr<const StockScenery>> sceneries;
    std::vector<std::shared_ptr<const StockDynamicMesh>> dynamic_meshes;
    std::vector<std::shared_ptr<const StockPicture>> pictures;          // by library number, as libraries
    std::vector<Chunk> chunks;
    std::shared_ptr<Buffer> submeshes, objects, surfaces, weights;
    std::shared_ptr<const std::vector<SubmeshRecord>> submesh_records;
    std::shared_ptr<const std::vector<ObjectRecord>> object_records;

    std::uint32_t slot_of(world::TextureRef texture, std::uint32_t otherwise) const;
    world::LightSource light_source_of(world::TextureRef texture) const;
};

class Stock {
public:
    Stock(Card &card, core::JobPool *jobs);

    core::Result<world::LibraryId> add_library(const world::AssetLibrary &assets);
    core::Result<SceneryId> add_scenery(world::LibraryId library, std::span<const world::Instance> instances, const world::SurfaceRanks &ranks);
    core::Result<world::DynamicMeshId> add_dynamic_mesh(world::LibraryId library, world::MeshId mesh);
    core::Result<world::TextureRef> add_picture(int width, int height);
    void remove(world::LibraryId library);
    void remove(SceneryId scenery);
    void remove(world::DynamicMeshId mesh);
    void remove(world::TextureRef picture);

    std::shared_ptr<const Shelf> shelf() const;
private:
    friend struct StockLibrary;
    friend struct StockScenery;
    friend struct StockDynamicMesh;
    core::Result<bool> add_textures(const world::AssetLibrary &assets, StockLibrary &to, Uploader &load);
    core::Result<bool> add_meshes(const world::AssetLibrary &assets, StockLibrary &to, Uploader &load);
    core::Result<bool> fill_tables(const world::AssetLibrary &assets, StockLibrary &to, Uploader &load);
    template <class F>
    void change_shelf(F &&change);

    Memory &memory_;
    TextureTable &textures_;
    core::JobPool *jobs_;
    Copies &copies_;                    // what was added goes to the card with them, before every picture; nothing here waits for it
    GeometryStore geometry_;
    std::mutex tables_lock_;            // over adding to the tables and taking away from them
    Table<SubmeshRecord> submeshes_;
    Table<ObjectRecord> objects_;
    Table<SurfaceRecord> surfaces_;
    Table<std::uint32_t> weights_;

    mutable std::mutex shelf_lock_;
    std::shared_ptr<const Shelf> shelf_ = std::make_shared<const Shelf>();
};

} // namespace render
