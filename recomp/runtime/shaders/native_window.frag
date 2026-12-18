#version 450
// The finished picture into the window's image pixel for pixel, in the pass that also clears the rest of that image (blit_to_window's
// one pass, 2026-12-04): each pixel of the box takes its own texel of the picture, with the alpha 1 that opaque_picture wrote before.
layout(push_constant) uniform Push {
    ivec2 off;          // a pixel of the window to its texel of the picture: the picture's first column less the box's corner
} u;
layout(set = 0, binding = 0) uniform sampler2D pic;
layout(location = 0) out vec4 o_col;

void main()
{
    o_col = vec4(texelFetch(pic, ivec2(gl_FragCoord.xy) + u.off, 0).rgb, 1.0);
}
