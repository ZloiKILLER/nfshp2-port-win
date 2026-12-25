#version 460
// The player's brightness, contrast, gamma and colours over the finished picture, menus and all. On a screen that shows more than white the
// lightest places keep how much lighter they are.
layout(push_constant) uniform Push {
    vec4 grade;         // x added, y contrast about the middle grey, z one over gamma, w saturation
    vec4 wash;          // times the colour; w contrast once more
} u;
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o_color;
void main()
{
    vec3 c = max(texelFetch(picture, ivec2(gl_FragCoord.xy), 0).rgb, 0.0);
    float over = max(max(max(c.r, c.g), c.b), 1.0);
    c = pow(clamp((c / over - 0.5) * u.grade.y + 0.5 + u.grade.x, 0.0, 1.0), vec3(u.grade.z));
    c = mix(vec3(dot(c, vec3(0.299, 0.587, 0.114))), c, u.grade.w);
    o_color = vec4(clamp(((c - 0.5) * u.wash.w + 0.5) * u.wash.rgb, 0.0, 1.0) * over, 1.0);
}
