// Texture x the light on it. REFLECTS: plus the picture of the surroundings, by the gloss map in the texture's alpha if it has one.
layout(constant_id = 0) const bool CUT = false;
layout(constant_id = 1) const bool REFLECTS = false;
#include "textures.glsl"
#include "view.glsl"
#include "own_level.glsl"
#include "around.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 3) in vec4 v_reflects;
layout(location = 4) flat in uint v_texture;
layout(location = 5) flat in float v_cut;
layout(location = 7) flat in uint v_levels;
#ifdef SIDE_MIRRORS
#include "side_mirrors_frag.glsl"
layout(location = 8) in vec4 v_side[2];
layout(location = 10) flat in vec4 v_cell[2];
layout(location = 12) flat in vec4 v_soft[2];
#endif
layout(location = 0) out vec4 o_color;
void main()
{
    vec4 t = picture_there(v_texture, v_uv, v_levels);
    if (CUT && t.a * v_color.a < v_cut) discard;
    vec3 c = t.rgb * v_color.rgb;
#ifdef SIDE_MIRRORS
    c *= past_mirror(v_side[0], v_cell[0], v_soft[0]) * past_mirror(v_side[1], v_cell[1], v_soft[1]);           // what it reflects stays
#endif
    if (REFLECTS) {
        vec3 there = around(), lit_there = min(there * v_color.rgb, 1.0);
        c = mix(clamp(c + there * v_reflects.x + lit_there * (t.a * v_reflects.y + v_reflects.w), 0.0, 1.0), lit_there, v_reflects.z);
    }
    o_color = vec4(clamp(c, 0.0, 1.0), 1.0);
}
