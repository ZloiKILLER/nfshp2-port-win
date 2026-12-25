// The sum of world::fog_cover (world/environment.h): how much of the fog's colour covers what is `ahead` metres in front of the camera.
// Told by one over the distance, which is what the depth picture and gl_FragCoord.w hold: no division is needed.
// curve: x one over the start, y one over (one over the start less one over the full distance), z the power, w the most it covers.
float fog_cover(float one_over_ahead, vec4 curve)
{
    return curve.w * pow(clamp((curve.x - min(one_over_ahead, 0.25)) * curve.y, 0.0, 1.0), curve.z);          // 0.25: kFogFromHere
}
