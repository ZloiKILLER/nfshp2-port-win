// cull_emit.comp for a card that draws a whole bucket as one (render/gather.h): a record for each draw as there, but instead of its
// command where its triangles go in the merged list; and one command a bucket. One group works on one word of marks.
layout(local_size_x = 32) in;
#include "cull.glsl"
struct Gather { uint first_triangle, first_index, draw, chunk; };
layout(set = 0, binding = 7, std430) readonly buffer Buckets { Bucket buckets[]; };
layout(set = 0, binding = 8, std430) writeonly buffer Groups { uint groups[]; };        // how many groups of gather.comp there is work for
layout(set = 0, binding = 9, std430) writeonly buffer Commands { DrawCommand commands[]; };
layout(set = 0, binding = 10, std430) writeonly buffer Records { DrawRecord records[]; };
layout(set = 0, binding = 11, std430) readonly buffer Slides { vec2 slides[]; };
layout(set = 0, binding = 13, std430) buffer Told { uint draws, triangles; } told;
layout(set = 0, binding = 15, std430) writeonly buffer Gathers { Gather gathers[]; };
layout(set = 0, binding = 16, std430) writeonly buffer Blocks { uint blocks[]; };

shared uint triangles_of[32];

uint before(uint i)
{
    uint bits = (i & 31u) == 0u ? 0u : uint(bitCount(marks[i >> 5] & ((1u << (i & 31u)) - 1u)));
    return marks[range.before_at + (i >> 5)] + bits;
}

uint triangles_before(uint i)
{
    uint word = i >> 5, sum = marks[triangles_at(word)];
    for (uint k = word << 5; k < i; ++k)
        if ((marks[word] & (1u << (k & 31u))) != 0u) sum += submesh_of(candidates[range.first + k]).index_count / 3u;
    return sum;
}

void main()
{
    uint i = gl_GlobalInvocationID.x, word = gl_WorkGroupID.x, bit = gl_LocalInvocationIndex, words = (range.count + 31u) / 32u;
    bool there = i < range.count;
    Candidate c = candidates[range.first + min(i, range.count - 1u)];
    Submesh s = submesh_of(c);
    bool drawn = there && (marks[word] & (1u << bit)) != 0u;
    triangles_of[bit] = drawn ? s.index_count / 3u : 0u;
    memoryBarrierShared();
    barrier();
    if (!there) return;
    if (i == 0u) {
        uint all = marks[triangles_at(words)], count = marks[range.before_at + words];
        groups[0] = (all + 63u) / 64u;
        groups[1] = 1u;
        groups[2] = 1u;
        gathers[count] = Gather(all, 0u, 0u, kNone);
        gathers[count + 1u] = Gather(kNone, 0u, 0u, kNone);
    }
    uint first = marks[triangles_at(word)];
    for (uint k = 0u; k < bit; ++k) first += triangles_of[k];
    Bucket bucket = buckets[c.bucket];
    if (i == bucket.first) commands[c.bucket] = DrawCommand((triangles_before(bucket.first + bucket.count) - first) * 3u, 1u, first * 3u, 0, 0u);
    if (!drawn) return;

    uint at = before(i), to = at - before(bucket.first), count = triangles_of[bit];
    gathers[at] = Gather(first, s.first_index, to, bucket.chunk);
    for (uint k = (first + 63u) / 64u; k * 64u < first + count; ++k) blocks[k] = at;
    Object o = object_of(c);
    uint cut = c.flags >> 8 & 0xffu;
    vec4 more = vec4(slides[c.flags >> 16], cut == 0u ? 0.0 : (float(cut) - 0.25) / 255.0, float(c.flags >> kLayerShift & 3u));
    records[bucket.first + to] = DrawRecord(o.row0, o.row1, o.row2, o.tint, more, uvec4(c.textures, c.light, c.surface, (c.flags & 0xffu) | uint(s.first_vertex) << 8));
    atomicAdd(told.draws, 1u);
    atomicAdd(told.triangles, count);
}
