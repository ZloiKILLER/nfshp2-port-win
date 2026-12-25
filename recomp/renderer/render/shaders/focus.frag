#version 460
// What is out of focus: the soft picture over the sharp one, as much as the depth of each pixel says (world::softness).
layout(set = 0, binding = 0) uniform sampler2D soft;
layout(set = 0, binding = 1) uniform sampler2D depth;
layout(push_constant) uniform Push {
    vec4 lens;          // sharp from one over this distance down to one over that; one over how much past them it is all soft; how soft all of it is
    vec4 line;          // 1 / ahead = depth * x + y
} u;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;
void main()
{
    float one_over = texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r * u.line.x + u.line.y;
    float a = max(clamp(max(one_over - u.lens.x, u.lens.y - one_over) * u.lens.z, 0.0, 1.0), u.lens.w);
    o_color = vec4(textureLod(soft, uv, 0.0).rgb * a, a);
}
