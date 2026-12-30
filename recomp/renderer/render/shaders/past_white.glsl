// On a screen that shows more than white: what is lighter than that in the picture (radiance.glsl) brought under the screen's peak, `top`
// times white, written by sRGB's curve carried on past 1 (bright.frag reads it so). Up to white the picture stays as it is; from there on
// it goes over into the peak, which 2 top - 1 times white and all above are shown as. The lightest of the three colours goes by the curve
// and takes the others with it, so a red lamp stays red. top 1: nothing is lighter than white.
vec3 past_white(vec3 c, float top)
{
    if (top <= 1.0) return clamp(c, 0.0, 1.0);
    c = max(c, vec3(0.0));
    float most = max(c.r, max(c.g, c.b));
    if (most <= 1.0) return c;
    float room = top - 1.0, over = min((pow((most + 0.055) / 1.055, 2.4) - 1.0) / room, 2.0);
    float shown = 1.055 * pow(1.0 + room * over * (1.0 - 0.25 * over), 1.0 / 2.4) - 0.055;
    // At the peak what is nearly white becomes white.
    float pale = min(c.r, min(c.g, c.b)) / most;
    return mix(c * (shown / most), vec3(shown), smoothstep(1.70, 2.0, over) * smoothstep(0.78, 0.87, pale));
}
