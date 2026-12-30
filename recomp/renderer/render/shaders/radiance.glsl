// Light past white, for a screen that shows more than white: of what shines by itself (world::LightSource), of the sky, and of what glints.
// The picture stays in its own colours: over 1 is lighter than white, and past_white.glsl brings it under the screen's peak at the very
// end. Plain white stays white. The numbers were found by Saryx22 on a screen of 1180 nits. view.glsl comes before.
// view.past_white: x: the screen's peak, times white (1: it shows no more than white); y: 1 - 1 / x; z: how much over 1 comes to the peak.
const uint kSun = 1u, kGlare = 2u, kCarLamp = 3u, kFire = 4u;           // 5: a spark

bool shows_past_white() { return view.past_white.x > 1.0; }
float most_of(vec3 c) { return max(c.r, max(c.g, c.b)); }

vec3 shining(vec3 c, uint source)
{
    if (source == 0u || !shows_past_white()) return c;
    float most = most_of(c), core = smoothstep(0.30, 1.0, most), hot = smoothstep(0.65, 1.0, most);
    if (source == kGlare) return c * (1.0 + view.past_white.y * 0.060 * core * core);
    if (source == kSun) return c * (1.0 + view.past_white.z * core * (0.18 + 0.82 * hot));
    float strength = source == kCarLamp ? 0.71 : source == kFire ? 0.46 : 0.96;
    return c * (1.0 + view.past_white.z * strength * core * core * (0.52 + 0.48 * hot));
}

vec3 shining_sky(vec3 c)                // a little, by its clouds
{
    if (!shows_past_white()) return c;
    float cloud = smoothstep(0.24, 1.0, dot(c, vec3(0.2126, 0.7152, 0.0722)));
    return c * (1.0 + view.past_white.y * (0.024 * cloud + 0.116 * cloud * cloud));
}

// What comes to a reflection on top. of_dull: how much, where it is not a light one.
vec3 glint(vec3 c, float of_dull)
{
    float light = smoothstep(0.72, 1.0, most_of(c));
    return c * mix(view.past_white.y * of_dull, view.past_white.z, light * light);
}
