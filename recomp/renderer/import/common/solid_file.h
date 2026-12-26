// The models of one file, unpacked to plain vertices and triangles, part by part as the disc has them.
#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/files.h"
#include "core/geometry.h"
#include "core/math.h"
#include "core/name.h"
#include "core/result.h"
#include "import/common/chunks.h"
#include "world/mesh.h"
#include "world/model.h"

namespace disc {

struct PartVertex {
    core::Vec3 position;
    core::Vec2 uv;
    std::uint16_t colour = 0;           // 5 bits red, green, blue, 1 bit alpha, from the lowest up
    core::Vec3 normal;                  // zero: none
};

struct Part {                           // up to 30 vertices with one picture
    core::NameHash picture;
    core::NameHash light_material;      // none: the default one
    bool lit = false;
    bool road_shine = false;
    bool reflects = false;
    bool gloss = false;
    bool hidden = false;                // the game does not draw it as it lies
    int group = 0;                      // the data's number for parts that belong together (a car's panels)
    core::Aabb bounds;
    world::FacingCone cone;
    float density = 0;                  // how many times the picture lies on a square metre; 0: the data does not say
    std::int16_t facing_z = 0;          // the words of the cone the density is weighed by: own_level.h
    std::uint16_t facing_angle = 0;
    std::vector<PartVertex> vertices;
    std::vector<std::uint32_t> triangles;               // wound counter-clockwise from the side the normals point to
};

struct Solid {
    std::string name;
    core::NameHash hash;
    core::NameHash motion_of;           // another solid whose motion it follows
    bool flip_book_page = false;        // several solids of one hash: the pages in file order
    bool starts_anywhere = false;       // each thing that shows it is at another place of its motion: flags do not wave in step
    bool on_bones = false;              // a person: bone numbers lie in the low bits of its vertices
    int vertex_count = 0;               // as the header says
    int original_vertex_count = 0;
    core::Aabb bounds;
    core::Affine pivot;
    world::RigidMotion motion;
    std::vector<Part> parts;
};

// All solids of all lists in the file. An error names the first solid that cannot be read.
core::Result<std::vector<Solid>> read_solids(std::span<const std::byte> file);

} // namespace disc
