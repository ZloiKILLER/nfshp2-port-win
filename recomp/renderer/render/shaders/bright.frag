#version 460
// The finished picture (sRGB's curve carried on past 1) into the window of a screen that shows more than white: the white of the
// picture lands on the white the system shows other windows at, and the screen's peak is the limit of each of the three colours, the hue kept.
layout(push_constant) uniform Push {
    float scale;        // scRGB: that white over 80 nits; HDR10: that white in nits
    float peak;         // the screen's peak over that white; 1: nothing is lighter than white
    int hdr10;          // PQ in BT.2020, else scRGB: linear, 1 = 80 nits
} u;
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;

vec3 pq(vec3 nits)
{
    vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375));
}

void main()
{
    vec3 c = clamp(texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb, 0.0, u.peak > 1.0 ? 100.0 : 1.0);
    vec3 light = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
    float most = max(light.r, max(light.g, light.b));
    if (most > u.peak) light *= u.peak / most;
    if (u.hdr10 != 0) {
        const mat3 to2020 = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956);
        light = pq(max(to2020 * light, 0.0) * u.scale);
    } else {
        light *= u.scale;
    }
    o_color = vec4(light, 1.0);
}
