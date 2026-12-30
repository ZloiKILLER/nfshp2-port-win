#version 460
// Bloom's first step: the picture at half size, bright places brighter than they are.
layout(location = 0) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(push_constant) uniform Push { vec2 texel; } u;           // of the scene
layout(location = 0) out vec4 o_color;
void main()
{
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int x = -2; x <= 2; ++x)
        for (int y = abs(x) - 2; y <= 2 - abs(x); ++y) {
            float w = exp(-float(x * x + y * y) * 0.5);
            vec3 c = clamp(textureLod(scene, uv + vec2(x, y) * u.texel, 0.0).rgb, 0.0, 1.0);         // the same glow whatever the screen shows past white
            sum += c / (c + 1.0) * w;
            weights += w;
        }
    sum /= weights;
    vec3 light = sum / max(1.0 - sum, vec3(0.01));
    float over = max(max(max(light.r, light.g), light.b) - 1.0, 0.0);
    o_color = vec4(light * (0.5 + 2.0 * over / (over + 1.0)), 1.0);
}
