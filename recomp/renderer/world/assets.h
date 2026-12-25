// A closed set of textures, materials, meshes and models: every id in it points into it.
#pragma once
#include <unordered_map>
#include <vector>

#include "world/material.h"
#include "world/mesh.h"
#include "world/model.h"
#include "world/texture.h"

namespace world {

struct AssetLibrary {
    std::string name;                   // for the log
    std::vector<Texture> textures;
    std::vector<Material> materials;
    std::vector<Mesh> meshes;
    std::vector<Model> models;

    const Texture &operator[](TextureId id) const { return textures[id.index]; }
    const Material &operator[](MaterialId id) const { return materials[id.index]; }
    const Mesh &operator[](MeshId id) const { return meshes[id.index]; }
    const Model &operator[](ModelId id) const { return models[id.index]; }
};

namespace detail {
template <class Id, class T>
Id find_by_hash(const std::vector<T> &list, core::NameHash hash)
{
    for (std::uint32_t i = 0; i < list.size(); ++i)
        if (list[i].hash == hash) return Id{i};
    return {};
}
} // namespace detail

inline TextureId find_texture(const AssetLibrary &a, core::NameHash hash) { return detail::find_by_hash<TextureId>(a.textures, hash); }
inline MeshId find_mesh(const AssetLibrary &a, core::NameHash hash) { return detail::find_by_hash<MeshId>(a.meshes, hash); }
inline ModelId find_model(const AssetLibrary &a, core::NameHash hash) { return detail::find_by_hash<ModelId>(a.models, hash); }

} // namespace world
