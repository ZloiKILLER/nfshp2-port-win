#version 450
// The settings' brightness, contrast and gamma on the finished picture. Its alpha is left as it is: a later frame may read it.
layout(push_constant) uniform Push {
    float brightness;   // added, -0.5..0.5
    float contrast;     // around the middle grey, 1 changes nothing
    float gamma;        // above 1 lighter, 1 changes nothing
    float opaque;       // 1: this is the picture's last pass, and its alpha goes to 1 for the window (what native_opaque.frag did)
#ifdef PHOTO
    float colour;       // a trial build's (HP2_DEBUGCAM): 0 Normal, 1 Vivid, 2 Warm, 3 Cold
#endif
} u;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(location = 0) out vec4 o_col;

void main()
{
    vec4 c = texelFetch(scene, ivec2(gl_FragCoord.xy), 0);
    // opaque +2: HDR on (native_hdr.frag), what is past white kept
    vec3 rgb = (c.rgb - 0.5) * u.contrast + 0.5 + u.brightness;
    rgb = u.opaque >= 1.5 ? max(rgb, vec3(0.0)) : clamp(rgb, 0.0, 1.0);
    rgb = pow(rgb, vec3(1.0 / u.gamma));
#ifdef PHOTO
    // the colours, mild as a display's own presets are: Vivid more saturation and a touch of contrast, Warm and Cold a tint that
    // keeps the light's level (the photo filters' strong ones are Photo Mode's, native_post.frag)
    const int k = int(u.colour + 0.5);
    if (k != 0) {
        const float l = dot(rgb, vec3(0.299, 0.587, 0.114));
        if (k == 1) rgb = (mix(vec3(l), rgb, 1.23) - 0.5) * 1.046 + 0.5;     // (the user: a tenth milder than 1.30 and 1.06, then both 15 % less: 1.23, 1.046)
        else rgb *= k == 2 ? vec3(1.06, 1.0, 0.88) : vec3(0.90, 0.98, 1.08);
        rgb = u.opaque >= 1.5 ? max(rgb, vec3(0.0)) : clamp(rgb, 0.0, 1.0);
    }
#endif
    o_col = vec4(rgb, mod(u.opaque, 2.0) > 0.5 ? 1.0 : c.a);
}
