// side_mirrors_vert.glsl says what it is.
layout(set = 1, binding = 7) uniform sampler2D side_mirrors;

// How much of its light the paint keeps.
float past_mirror(vec4 at, vec4 cell, vec4 soft)
{
    if (cell.w <= 0.0 || at.w <= 0.0 || at.z <= 0.0 || any(greaterThan(abs(at.xy - 0.5), vec2(0.5)))) return 1.0;
    vec2 where = cell.xy + at.xy * cell.z;
    vec2 wide = textureLod(side_mirrors, where, soft.w).rg;
    if (wide.x <= 0.0) return 1.0;
    float gap = at.z - wide.y / wide.x * soft.x, level = min(log2(clamp(gap * soft.y, 1.0, soft.z)), soft.w);
    vec2 apart = exp2(level) * 0.5 / vec2(textureSize(side_mirrors, 0));
    vec2 m = 0.25 * (textureLod(side_mirrors, where - apart, level).rg + textureLod(side_mirrors, where + apart, level).rg +
                     textureLod(side_mirrors, where + vec2(apart.x, -apart.y), level).rg + textureLod(side_mirrors, where + vec2(-apart.x, apart.y), level).rg);
    if (m.x <= 0.0) return 1.0;
    // not before the mirror; softly out where the surface turns from the light, and from one metre past the mirror to two
    return 1.0 - m.x * cell.w * smoothstep(-0.08, -0.05, at.z - m.y / m.x * soft.x) * smoothstep(0.02, 0.22, at.w) * (1.0 - smoothstep(1.0, 2.0, at.z));
}
