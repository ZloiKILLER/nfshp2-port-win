// The shadow of a car's side mirrors on its own paint: each mirror as the sun sees it, in a small cell of a map like the cars' own (shadow_cast.*):
// how much of the light is kept off, and that times how deep in the mirror. The mirror itself is drawn without this, so nothing shades itself.
struct SideMirror {         // render/records.h, SideMirrorRecord; Shadows::pair_records
    vec4 across, down;      // the cell's axes; w: one over its width in metres
    vec4 along;             // from the light on; w: where the mirror begins on it
    vec4 middle;            // the mirror's, in the world; w: the shadow's strength
    vec4 cell;              // its corner in the map, its size there; w: the map's last level
    vec4 look;              // how deep the mirror is, texels of the soft edge for each metre past it, the most of them
};
layout(set = 1, binding = 8, std430) readonly buffer SideMirrors { SideMirror side_mirrors[]; };

// Where a place lies in the mirror's shadow: in its cell, 0 to 1; metres past where the mirror begins; how much the surface faces the light.
vec4 beside(SideMirror m, vec3 place, vec3 n)
{
    vec3 from = place - m.middle.xyz;
    return vec4(dot(from, m.across.xyz) * m.across.w + 0.5, dot(from, m.down.xyz) * m.down.w + 0.5, dot(from, m.along.xyz) - m.along.w, -dot(n, m.along.xyz));
}
