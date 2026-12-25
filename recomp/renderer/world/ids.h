// Which texture, material, mesh, model. An id is a place in the lists of one AssetLibrary and means nothing outside it.
#pragma once
#include "core/handle.h"

namespace world {

using TextureId = core::Handle<struct TextureTag>;
using MaterialId = core::Handle<struct MaterialTag>;
using MeshId = core::Handle<struct MeshTag>;
using ModelId = core::Handle<struct ModelTag>;

// A library as the renderer holds it, given by Renderer::add_library. Importers leave it empty.
using LibraryId = core::Handle<struct LibraryTag>;

struct TextureRef {                     // a texture in any library
    LibraryId library;
    TextureId texture;
    constexpr bool valid() const { return library.valid() && texture.valid(); }
    friend constexpr bool operator==(TextureRef, TextureRef) = default;
};

} // namespace world
