#version 450
// Shadows: High. The map's coarse sketch (2026-12-02, the user's word: the car shadows' cost on the UHD 630): for the cars' cells in
// use, each 64 x 64 blocks, and for every block whether the car's body is in it and whether its glass is (native_vk.cpp,
// shadow_occ). native_shadow.frag asks it about the square of the map a pixel's taps can reach: with neither there, every tap
// would find nothing (the pixel has no shadow); with no glass there, every glass tap would find nothing (it skips them). So the
// sketch has to miss nothing: a block is "empty" only when every texel of it is 0.
// The image: 8 x 4 cells of 64 x 64 texels, in the map's order of the cars' cells; a texel is (body ? 1 : 0) + (glass ? 2 : 0), of 255.
// The working build (2026-12-02, the user's "let us make the shadows faster too"): + 4 where every texel of the block is the body
// (none 0): a pixel whose taps can reach only such blocks is inside the car's shadow, every tap all body (native_shadow.frag).
layout(push_constant) uniform Push {
    mat4 to;
    vec4 rect;
    vec4 colour;
    vec4 view;
    float mode;
    float texel;        // the block's side in the map's texels: the cell's over 64
    float low, high;
    vec4 dbg;
} u;
layout(set = 1, binding = 0) uniform sampler2D map;
layout(location = 0) out vec4 o_col;

void main()
{
    const int B = int(u.texel + 0.5);
    ivec2 base = ivec2(gl_FragCoord.xy) * B;                // the block's first texel: a cell of 64 blocks is one of B * 64 texels
    vec2 size = vec2(textureSize(map, 0));
    ivec2 glass_at = ivec2(0, 4 * 64 * B);                  // the glass: four rows of cells below (native_vk.cpp, kShadowDown)
    // each gather is taken at the corner its four share (texels x, x + 1 and y, y + 1), where which four it is can not be in doubt
    bool body = false, glass = false, full = true;
    for (int y = 0; y < B && (full || !body); y += 2)
        for (int x = 0; x < B && (full || !body); x += 2) {
            vec4 g = textureGather(map, (vec2(base + ivec2(x, y)) + 1.0) / size, 0);
            body = body || any(greaterThan(g, vec4(0.0)));
            full = full && all(greaterThan(g, vec4(0.0)));
        }
    for (int y = 0; y < B && !glass; y += 2)
        for (int x = 0; x < B && !glass; x += 2) {
            vec4 g = textureGather(map, (vec2(base + glass_at + ivec2(x, y)) + 1.0) / size, 0);
            glass = any(greaterThan(g, vec4(0.0)));
        }
    o_col = vec4(float((body ? 1 : 0) + (glass ? 2 : 0) + (full ? 4 : 0)) / 255.0, 0.0, 0.0, 0.0);
}
