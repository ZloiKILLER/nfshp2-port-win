#version 460
// This picture and the ones before in one (render/joined.h). What they held of a place is taken from where it was then. It counts as far
// as something like it is round the pixel now; not where another thing hid the place, or it was out of the picture.
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(set = 0, binding = 1) uniform sampler2D depth;
layout(set = 0, binding = 2) uniform sampler2D ways;
layout(set = 0, binding = 3) uniform sampler2D before;
layout(push_constant) uniform Push {
    vec4 was_x, was_y, was_w;           // of (pixel, depth, 1), of what stands in the world: its clip place in the picture before
    vec4 look;              // xy: how far this picture is off its pixels' middles; z: how much of it counts; w: 0: what lies behind the world stays where it is on the screen
} u;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;

// Brightness and two differences of colour: among grey things nothing red counts as like them, however light and dark they are.
vec3 parts(vec3 c) { return vec3(dot(c, vec3(0.25, 0.5, 0.25)), 0.5 * (c.r - c.b), dot(c, vec3(-0.25, 0.5, -0.25))); }
vec3 whole(vec3 p) { return vec3(p.x + p.y - p.z, p.x + p.z, p.x - p.y - p.z); }

// The picture before, as sharp as it is, between its pixels: Catmull and Rom's curve through four by four of them, without the corners.
vec3 sharp(vec2 at, vec2 size)
{
    vec2 middle = floor(at - 0.5) + 0.5, f = at - middle;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w = w1 + w2, t0 = (middle - 1.0) / size, t = (middle + w2 / w) / size, t3 = (middle + 2.0) / size;
    vec4 sum = vec4(textureLod(before, t, 0.0).rgb, 1.0) * w.x * w.y;
    sum += vec4(textureLod(before, vec2(t.x, t0.y), 0.0).rgb, 1.0) * w.x * w0.y + vec4(textureLod(before, vec2(t.x, t3.y), 0.0).rgb, 1.0) * w.x * w3.y;
    sum += vec4(textureLod(before, vec2(t0.x, t.y), 0.0).rgb, 1.0) * w0.x * w.y + vec4(textureLod(before, vec2(t3.x, t.y), 0.0).rgb, 1.0) * w3.x * w.y;
    return sum.rgb / sum.a;
}

void main()
{
    const float kSpread = 1.25;                         // how far from the mean of the nine round it, in their deviations
    ivec2 at = ivec2(gl_FragCoord.xy), size = textureSize(picture, 0), nearest = at;
    float d = -1.0;
    vec3 mean = vec3(0.0), squares = vec3(0.0), now = vec3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            ivec2 p = clamp(at + ivec2(x, y), ivec2(0), size - 1);
            float e = texelFetch(depth, p, 0).r;
            if (e > d) d = e, nearest = p;              // the edge of a thing goes with the thing
            vec3 c = texelFetch(picture, p, 0).rgb;
            if (x == 0 && y == 0) now = c;
            c = parts(c);
            mean += c, squares += c * c;
        }
    }
    vec2 way = texelFetch(ways, nearest, 0).rg;
    bool moves = way != vec2(0.0);
    if (!moves && (d > 0.0 || u.look.w > 0.0)) {
        vec4 p = vec4(vec2(nearest) + 0.5, d, 1.0);
        float w = dot(u.was_w, p);
        way = w > 0.0 ? vec2(nearest) + 0.5 - u.look.xy - (vec2(dot(u.was_x, p), dot(u.was_y, p)) / w * 0.5 + 0.5) * vec2(size) : vec2(1.0e4);
    }
    o_color = vec4(now, moves ? 1.0 : 0.0);
    vec2 was = gl_FragCoord.xy - way;
    if (u.look.z >= 1.0 || any(lessThan(was, vec2(0.0))) || any(greaterThan(was, vec2(size)))) return;
    if (abs(textureLod(before, was / vec2(size), 0.0).a - o_color.a) > 0.5) return;
    mean /= 9.0;
    vec3 most = kSpread * sqrt(max(squares / 9.0 - mean * mean, 0.0));
    o_color.rgb = mix(whole(clamp(parts(sharp(was, vec2(size))), mean - most, mean + most)), now, u.look.z);
}
