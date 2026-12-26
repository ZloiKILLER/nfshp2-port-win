// The third part of a vertex (render/packed_vertex.h): three half floats of colour, then 7 bits of alpha and 9 that say how finely the
// picture lies there (own_level.glsl).
vec4 color_of(uvec2 words) { return vec4(unpackHalf2x16(words.x), unpackHalf2x16(words.y & 0xffffu).x, float(words.y >> 16 & 127u) / 127.0); }
uint levels_of(uvec2 words) { return words.y >> 23; }
uvec2 words_of(uvec4 shorts) { return uvec2(shorts.x | shorts.y << 16, shorts.z | shorts.w << 16); }
