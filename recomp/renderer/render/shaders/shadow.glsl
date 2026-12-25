// For the two shaders that lay shadows: the map read, and how a place lies. They have `depth`, `map` and place_at().

// How much of the light the object keeps from a place `along` metres past where the object, `deep` metres of it, begins on the ray.
// half_reads: two places of the map for the soft edge, not four.
float shade_behind(vec2 where, float level, float along, float deep, bool half_reads)
{
    vec2 apart = exp2(level) * 0.5 / vec2(textureSize(map, 0));
    vec2 m = textureLod(map, where - apart, level).rg + textureLod(map, where + apart, level).rg;
    if (half_reads) m *= 0.5;
    else m = 0.25 * (m + textureLod(map, where + vec2(apart.x, -apart.y), level).rg + textureLod(map, where + vec2(-apart.x, apart.y), level).rg);
    if (m.x <= 0.0) return 0.0;
    // The place is behind the object's farthest part on this ray. A tyre stands a little in the road, so the road just there is as
    // much as a hand's breadth before that part, and has the whole of the shadow all the same: it falls on no part of the object.
    return m.x * smoothstep(-0.08, -0.05, along - m.y / m.x * deep);
}

// Which way the place faces, by the nearer of the pixels on each side, turned to the side one sees; nothing if they do not tell.
vec3 way_up(ivec2 pixel, vec3 at, vec3 eye)
{
    vec3 x1 = place_at(pixel + ivec2(1, 0)) - at, x0 = at - place_at(pixel - ivec2(1, 0));
    vec3 y1 = place_at(pixel + ivec2(0, 1)) - at, y0 = at - place_at(pixel - ivec2(0, 1));
    // Past the picture's edge place_at() gives back the place itself: a difference of rounding alone, which would win as the nearer one.
    ivec2 last = textureSize(depth, 0) - 1;
    if (pixel.x >= last.x) x1 = x0;
    if (pixel.y >= last.y) y1 = y0;
    if (pixel.x <= 0) x0 = x1;
    if (pixel.y <= 0) y0 = y1;
    vec3 n = cross(dot(x1, x1) < dot(x0, x0) ? x1 : x0, dot(y1, y1) < dot(y0, y0) ? y1 : y0);
    float size = length(n);
    if (size <= 1e-12) return vec3(0.0);
    return dot(n, eye - at) < 0.0 ? n / -size : n / size;
}
