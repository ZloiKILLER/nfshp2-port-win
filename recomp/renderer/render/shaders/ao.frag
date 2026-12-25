#version 460
// Ambient occlusion: how much of the sky a place of the world has lost to what stands by it, from the world's depth without cars. For
// every second pixel each way; ao_blur.frag smooths away the pattern of looks, which is a four by four one.
// Out: x what is lost, y one over the distance ahead.
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1) uniform sampler2D ladder;      // ao_ladder.comp: its level 0 is half of the depth
layout(push_constant) uniform Push {
    vec4 line;          // 1 / ahead = depth * x + y; zw: 2 over the picture's size
    vec4 spread;        // xy: tangents of the half angles; z: how far it reaches, metres; w: how far on the picture at most, pixels
    ivec4 looks;        // how many; how many levels the ladder has; the picture's last pixel
} u;
layout(location = 0) out vec2 o_lost;

vec3 place(ivec2 at, float d) { return vec3(((vec2(at) + 0.5) * u.line.zw - 1.0) * u.spread.xy, 1.0) / (d * u.line.x + u.line.y); }
vec3 near_place(ivec2 at)
{
    at = clamp(at, ivec2(0), u.looks.zw);
    return place(at, texelFetch(depth, at, 0).r);
}
vec3 far_place(ivec2 at, int level)     // the depth of one pixel in the block round it
{
    at = clamp(at, ivec2(0), u.looks.zw);
    return place(at, texelFetch(ladder, min(at >> level, textureSize(ladder, level - 1) - 1), level - 1).r);
}

void main()
{
    ivec2 at = ivec2(gl_FragCoord.xy) * 2 + 1;
    at = min(at, u.looks.zw);
    float d = texelFetch(depth, at, 0).r;
    o_lost = vec2(0.0, d * u.line.x + u.line.y);
    if (d <= 0.0) return;                               // the sky
    vec3 here = place(at, d);
    float far = length(here), fade = 1.0 - smoothstep(100.0, 160.0, far);
    if (fade <= 0.0) return;

    // the surface: by the neighbour that is nearer on each side, as at an edge the other is something else's
    vec3 x1 = near_place(at + ivec2(1, 0)) - here, x0 = here - near_place(at - ivec2(1, 0));
    vec3 y1 = near_place(at + ivec2(0, 1)) - here, y0 = here - near_place(at - ivec2(0, 1));
    // The last pixel has no neighbour after it: near_place() gives back the place itself, a difference of rounding alone, which would win as
    // the nearer one. The first has both, as at is never 0.
    if (at.x == u.looks.z) x1 = x0;
    if (at.y == u.looks.w) y1 = y0;
    float ax1 = dot(x1, x1), ax0 = dot(x0, x0);
    vec3 n = cross(ax1 < ax0 ? x1 : x0, dot(y1, y1) < dot(y0, y0) ? y1 : y0);
    float size = length(n);
    if (!(size > 1.0e-12 && size < 1.0e12)) return;
    n /= dot(n, here) > 0.0 ? -size : size;             // towards the camera

    // sixteen turns and sixteen distances over four by four pixels
    ivec2 cell = ivec2(gl_FragCoord.xy) & 3;
    const int bayer[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
    float turn = float(((cell.x + cell.y * 4) * 7) & 15) * (6.2831853 / 16.0), first = (float(bayer[cell.x + cell.y * 4]) + 0.5) / 16.0;
    float reach = clamp(u.spread.z / max(sqrt(min(ax1, ax0)), 1.0e-5), 3.0, u.spread.w);       // on the picture, pixels
    float level_above = 0.08 + 0.10 * smoothstep(25.0, 80.0, far), lost = 0.0;
    vec2 towards = vec2(cos(turn), sin(turn));
    const mat2 kNext = mat2(-0.7373688, 0.6754903, -0.6754903, -0.7373688);                    // by 2.3999632 radians, the golden angle
    float a_look = 1.0 / float(u.looks.x);
    for (int i = 0; i < u.looks.x; ++i, towards = kNext * towards) {
        float part = (float(i) + first) * a_look;
        vec2 off = towards * max(reach * part * sqrt(part), 1.0);      // closer in, for a sharp shade where things touch
        ivec2 to = ivec2(round(off));
        float out_ = length(vec2(to));
        int level = min(max(findMSB(int(out_)), 3) - 3, u.looks.y);
        vec3 v = (level == 0 ? near_place(at + to) : far_place(at + to, level)) - here;
        float d2 = dot(v, v);
        if (!(d2 > 1.0e-8 && d2 < 1.0e10)) continue;
        // what stands above the surface there, by its angle, the nearer the more. The first 4.5 cm count for nothing, or the flat
        // triangles of a round thing would shade each other; what is far nearer to the camera than this place is another thing before it
        float away = sqrt(d2), by = max(1.0 - away / u.spread.z, 0.0);
        float before = far - length(here + v), above = level_above + 0.15 * (1.0 - smoothstep(1.0, 3.0, out_));
        lost += max((dot(n, v) - 0.045) / away - above, 0.0) * by * by * (1.0 - smoothstep(1.0, 3.0, before));
    }
    o_lost.x = 0.9 * (1.0 - exp(-9.0 * lost / float(u.looks.x))) * fade;
}
