// Pictures by number. A card that takes any of them at any time has them all in one array. PAGES (Direct3D 11): the pictures of one
// size and kind lie in one pile, twelve piles are there at a time (render/card/texture_table.h, TextureWindow), and a number is the
// pile's place among them with the layer above it. A number is one for a whole triangle, so all four pixels of a quad take one way
// through the switch, and the levels of detail come out as they should.
#ifdef PAGES
layout(set = 0, binding = 0) uniform sampler2DArray pages[12];
#define FROM_ITS_PAGE(READ) \
    switch (number & 15u) { \
    case 0u: return READ(pages[0]); \
    case 1u: return READ(pages[1]); \
    case 2u: return READ(pages[2]); \
    case 3u: return READ(pages[3]); \
    case 4u: return READ(pages[4]); \
    case 5u: return READ(pages[5]); \
    case 6u: return READ(pages[6]); \
    case 7u: return READ(pages[7]); \
    case 8u: return READ(pages[8]); \
    case 9u: return READ(pages[9]); \
    case 10u: return READ(pages[10]); \
    default: return READ(pages[11]); \
    }
vec4 picture(uint number, vec2 uv)
{
    vec3 at = vec3(uv, float(number >> 4));
#define READ(page) texture(page, at)
    FROM_ITS_PAGE(READ)
#undef READ
}
vec4 picture_whole(uint number, vec2 uv)
{
    vec3 at = vec3(uv, float(number >> 4));
#define READ(page) textureLod(page, at, 0.0)
    FROM_ITS_PAGE(READ)
#undef READ
}
vec4 picture_by(uint number, vec2 uv, vec2 dx, vec2 dy)
{
    vec3 at = vec3(uv, float(number >> 4));
#define READ(page) textureGrad(page, at, dx, dy)
    FROM_ITS_PAGE(READ)
#undef READ
}
vec2 picture_size(uint number)
{
#define READ(page) vec2(textureSize(page, 0).xy)
    FROM_ITS_PAGE(READ)
#undef READ
}
vec4 picture_at(uint number, vec2 uv, float level)
{
    vec3 at = vec3(uv, float(number >> 4));
#define READ(page) textureLod(page, at, level)
    FROM_ITS_PAGE(READ)
#undef READ
}
#define picture_of_many picture
#define picture_of_many_at picture_at
#else
layout(set = 0, binding = 0) uniform sampler2D textures[];
#define picture(number, uv) texture(textures[number], uv)
#define picture_whole(number, uv) textureLod(textures[number], uv, 0.0)                 // of its largest level
#define picture_at(number, uv, level) textureLod(textures[number], uv, level)
#define picture_size(number) vec2(textureSize(textures[number], 0))                     // texels, of the same level
// for draws that hold things with several pictures
#define picture_of_many(number, uv) texture(textures[nonuniformEXT(number)], uv)
#define picture_of_many_at(number, uv, level) textureLod(textures[nonuniformEXT(number)], uv, level)
#define picture_by(number, uv, dx, dy) textureGrad(textures[nonuniformEXT(number)], uv, dx, dy)
#endif
