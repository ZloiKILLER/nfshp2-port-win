// A finished picture made sharper: RCAS of AMD's FidelityFX Super Resolution 1 (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT license: sharp_LICENSE.txt).
// It takes the four beside a pixel away from it, as much as leaves the result between black and white, and all three colours alike.
// step: to the pixel beside it; by: 0..1.
vec3 sharper(sampler2D from, vec2 uv, vec2 step, float by)
{
    vec3 e = clamp(textureLod(from, uv, 0.0).rgb, 0.0, 1.0);
    vec3 a = clamp(textureLod(from, uv - vec2(0.0, step.y), 0.0).rgb, 0.0, 1.0), b = clamp(textureLod(from, uv - vec2(step.x, 0.0), 0.0).rgb, 0.0, 1.0);
    vec3 c = clamp(textureLod(from, uv + vec2(step.x, 0.0), 0.0).rgb, 0.0, 1.0), d = clamp(textureLod(from, uv + vec2(0.0, step.y), 0.0).rgb, 0.0, 1.0);
    vec3 least = min(min(a, b), min(c, d)), most = max(max(a, b), max(c, d));
    vec3 room = max(-min(least, e) / max(4.0 * most, 1.0e-6), (1.0 - max(most, e)) / min(4.0 * least - 4.0, -1.0e-6));
    float w = clamp(max(max(room.r, room.g), room.b), -0.1875, 0.0) * by;
    return ((a + b + c + d) * w + e) / (4.0 * w + 1.0);
}
