#version 460
// The picture a moment before stays in this one. What is kept has finer steps than what is shown: of a picture of 8 bits a little would
// stay for good, where a fast screen takes away less than half a step at a time.
// SHOWN: what is kept, into the picture that is shown. Else this picture, over what is kept. The mask covers a quarter of the view, from
// its outer corner to the middle of the view, and lies mirrored in the other three.
// The game keeps so much of the picture before each time it draws one, thirty times a second. Each of ours keeps the part that comes to
// the same in the same time.
layout(constant_id = 0) const bool SHOWN = false;
layout(push_constant) uniform Push { vec4 kept; } u;            // at the view's edges, in its middle; z: the game's pictures since the last one of ours; w: 0: none before
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(set = 0, binding = 1) uniform sampler2D mask;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;
void main()
{
    vec3 c = texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb;
    if (SHOWN) {
        o_color = vec4(c, 1.0);
        return;
    }
    vec2 at = 1.0 - abs(uv * 2.0 - 1.0);
    float a = clamp(mix(u.kept.x, u.kept.y, max(at.x + at.y - 1.0, 0.0)) * textureLod(mask, at, 0.0).a, 1.0e-4, 0.97);
    a = pow(a, u.kept.z) * u.kept.w;
    o_color = vec4(c * (1.0 - a), 1.0 - a);
}
