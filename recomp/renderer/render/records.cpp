#include "render/records.h"

namespace render {

SurfaceRecord surface_record(const world::SurfaceLight &l, bool gloss_in_alpha)
{
    SurfaceRecord s;
    const bool by_map = gloss_in_alpha && !l.reflects_evenly;
    s.diffuse = core::vec4(l.diffuse, l.in_vertices ? -1.0f : l.vertex_colour_mix);
    s.specular = core::vec4(l.specular, by_map ? 1.0f : 0.0f);
    s.shine = {gloss_in_alpha ? l.gloss_power : l.shine_power, gloss_in_alpha ? l.gloss_strength : l.shine_strength,
               by_map ? l.gloss_low : l.reflection_low, by_map ? l.gloss_high : l.reflection_high};
    return s;
}

RigRecord rig_record(const world::LightRig &rig)
{
    RigRecord r;
    for (std::size_t i = 0; i < 3; ++i) {
        r.direction[i] = core::vec4(rig.lights[i].direction, 0);
        r.color[i] = core::vec4(rig.lights[i].colour, 0);
    }
    r.ambient = core::vec4(rig.ambient, 0);
    return r;
}

RigRecord default_rig() { return {}; }

} // namespace render
