#version 460
// The four by four pattern of ao.frag averaged, without running over the edges of things.
layout(set = 0, binding = 0) uniform sampler2D ao;
layout(push_constant) uniform Push { vec2 texel; } u;
layout(location = 0) out vec2 o_lost;
void main()
{
    float own = texelFetch(ao, ivec2(gl_FragCoord.xy), 0).g, sum = 0.0, weights = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 at = (gl_FragCoord.xy - 0.5 + vec2(i & 1, i >> 1) * 2.0) * u.texel;       // -1..2 round the pixel, four at a time
        vec4 lost = textureGather(ao, at, 0), apart = textureGather(ao, at, 1) / own - 1.0;
        vec4 w = 1.0 / (1.0 + apart * apart * 4.0e4);           // half a percent of distance apart is another surface
        sum += dot(lost, w);
        weights += dot(w, vec4(1.0));
    }
    o_lost = vec2(sum / weights, own);
}
