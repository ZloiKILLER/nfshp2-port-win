// On a screen that shows more than white: the lightest of the picture opened up to `top` times white, written by sRGB's curve carried
// on past 1 (bright.frag reads it so). top 1: as it is.
vec3 past_white(vec3 c, float top)
{
    if (top <= 1.0) return c;
    const vec3 kLuminance = vec3(0.2126390059, 0.7151686788, 0.0721923154);
    vec3 light = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
    float over = clamp((dot(light, kLuminance) - 0.6) / 0.4, 0.0, 1.0);
    light *= 1.0 + (top - 1.0) * over * over;
    float y = dot(light, kLuminance);
    if (y > top) light *= top / y;
    return mix(light * 12.92, 1.055 * pow(light, vec3(1.0 / 2.4)) - 0.055, greaterThan(light, vec3(0.0031308)));
}
