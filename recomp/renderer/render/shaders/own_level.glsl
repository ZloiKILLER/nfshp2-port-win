// A picture on a surface of the world. By the card's own measure, or, with TextureFilter::own (render/settings.h), at the level of detail the
// game works out: from the distance ahead and from how finely the picture lies there, however the surface is turned. The sampler then takes
// the nearest texel of a level, and the smoothed ones of the largest. view.glsl and textures.glsl come before.
// levels: render/packed_vertex.h, level_word.
const uint kLevelsByCard = 0u, kLevelsUnsaid = 1u, kLevelsSmallest = 255u, kLevelsSteep = 256u;

float far_level() { return log2(view.spread.w / gl_FragCoord.w); }         // 0 as far away as the camera's focal length, in lines of the game's picture

vec4 picture_there(uint number, vec2 uv, uint levels)
{
    uint word = levels & 255u;
    if (view.spread.w == 0.0 || word == kLevelsByCard) return picture(number, uv);
    float level = far_level();
    if (word == kLevelsSmallest) level = 99.0;
    else if (word != kLevelsUnsaid) {
        vec2 size = picture_size(number);
        level = level * ((levels & kLevelsSteep) != 0u ? 2.0 : 1.0) + float(word - 2u) / 16.0 - 9.75 + 0.5 * log2(size.x * size.y);
    }
    return picture_at(number, uv, level);
}
