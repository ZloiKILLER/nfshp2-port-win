#include "import/common/surface_rule.h"

namespace disc {

std::string describe(const SurfaceWords &w)
{
    std::string text;
    switch (w.blend) {
    case BlendWord::opaque: text = "opaque"; break;
    case BlendWord::lerp: text = "blended"; break;
    case BlendWord::add: text = "added"; break;
    case BlendWord::subtract: text = "subtracted"; break;
    }
    if (w.see_through != (w.blend != BlendWord::opaque)) text += w.see_through ? ", drawn with the see-through ones" : ", drawn with the solid ones";
    if (w.on_surface) text += ", on a surface";
    if (w.lit) text += ", lit";
    if (w.road_shine) text += ", shining as a road";
    if (w.reflects) text += ", reflecting";
    if (w.sky) text += ", sky";
    return text;
}

core::Result<world::MaterialClass> surface_class(const SurfaceWords &w)
{
    using enum world::MaterialClass;
    const core::Error unknown{"no material class for a surface that is " + describe(w)};
    if (w.see_through != (w.blend != BlendWord::opaque)) return unknown;
    const bool plain = !w.lit && !w.road_shine && !w.reflects;
    if (w.sky) {
        const bool known = plain && !w.on_surface && (w.blend == BlendWord::opaque || w.blend == BlendWord::lerp);
        return known ? core::Result<world::MaterialClass>(sky) : unknown;
    }
    switch (w.blend) {
    case BlendWord::opaque:
        if (plain) return solid;
        if (w.on_surface) return unknown;
        if (w.road_shine) return w.lit || w.reflects ? core::Result<world::MaterialClass>(unknown) : road;
        return w.reflects ? paint : lit;
    case BlendWord::lerp:
        if (plain) return w.on_surface ? decal : blend_lerp;
        return w.road_shine || w.on_surface ? core::Result<world::MaterialClass>(unknown) : glass;
    case BlendWord::add:
        return w.lit || w.reflects ? core::Result<world::MaterialClass>(unknown) : blend_add;          // a wet road's mask shines as well
    case BlendWord::subtract: break;
    }
    return unknown;
}

world::SurfaceLight light_of(world::SurfaceLight l, const SurfaceWords &w)
{
    if (!w.reflects) l.reflection_low = l.reflection_high = 0;
    if (!w.reflects && !w.road_shine) l.gloss_low = l.gloss_high = 0;                 // a road's shine goes by the same two numbers
    l.in_vertices = w.reflects && !w.lit;
    return l;
}

} // namespace disc
