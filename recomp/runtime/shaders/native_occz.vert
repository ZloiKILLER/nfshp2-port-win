#version 450
// Stage 7 of the user's plan (native_vk.cpp, "occlusion", 2026-12-11 23:45): the occluders drawn into their own depth, before the
// picture. A draw is a run of an occluder's strips in sight (native_objects.comp's mode 1), its first instance the object: its
// local-world matrix in this picture (one that moves: halfway's and the frame's, as native.vert's picture_mix) times its view's
// camera of this picture (the run's push constant in the scene's pass: the same numbers), the vertex as native.vert places it.
// No depth clamp here and no fragment shader: only what lies between the planes writes the depth.
layout(location = 0) in vec3 a_pos;
layout(location = 4) in float a_w;
layout(std430, set = 0, binding = 0) readonly buffer Occ { uint M[]; };     // native_objects.comp's Occ
layout(std430, set = 0, binding = 1) readonly buffer Pic { uint Q[]; };     // and its Pic
invariant gl_Position;

mat4 mat_at(uint w)
{
    return mat4(uintBitsToFloat(uvec4(M[w], M[w + 1u], M[w + 2u], M[w + 3u])), uintBitsToFloat(uvec4(M[w + 4u], M[w + 5u], M[w + 6u], M[w + 7u])),
                uintBitsToFloat(uvec4(M[w + 8u], M[w + 9u], M[w + 10u], M[w + 11u])), uintBitsToFloat(uvec4(M[w + 12u], M[w + 13u], M[w + 14u], M[w + 15u])));
}

void main()
{
    const uint ob = uint(gl_InstanceIndex) * 20u;
    const uint view = min(M[ob + 16u], 1u);
    mat4 l = mat_at(ob);
    const uint mid = M[ob + 17u];
    if (mid != 0u) {
        const mat4 h = mat_at(Q[42] + (mid - 1u) * 16u);
        precise float t = uintBitsToFloat(Q[40]);
        precise float u = 1.0 - t;
        for (int c = 0; c < 4; c++) {
            precise vec4 col = h[c] * u + l[c] * t;
            l[c] = col;
        }
    }
    const uint cw = view * 16u;
    const mat4 cam = mat4(uintBitsToFloat(uvec4(Q[cw], Q[cw + 1u], Q[cw + 2u], Q[cw + 3u])), uintBitsToFloat(uvec4(Q[cw + 4u], Q[cw + 5u], Q[cw + 6u], Q[cw + 7u])),
                          uintBitsToFloat(uvec4(Q[cw + 8u], Q[cw + 9u], Q[cw + 10u], Q[cw + 11u])), uintBitsToFloat(uvec4(Q[cw + 12u], Q[cw + 13u], Q[cw + 14u], Q[cw + 15u])));
    mat4 clip;
    for (int c = 0; c < 4; c++) {
        precise vec4 col = cam[0] * l[c][0] + cam[1] * l[c][1] + cam[2] * l[c][2] + cam[3] * l[c][3];
        clip[c] = col;
    }
    gl_Position = clip * vec4(a_pos, 1.0) * a_w;
}
