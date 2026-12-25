// What paint and glass reflect. In a race the six small pictures round a car, a cube; in a showroom the game's own round picture: its middle
// is what a surface that faces the camera reflects, its rim what lies straight behind the car.
// The place in the round picture is worked out at the corners of the triangles (lit.vert): that is the game's look, the reflection keeps to
// the panels of the body. The cube is looked into by the direction that such a place stands for, or by the one of the pixel itself. The
// game makes its round picture of the six with three quarters of their light.
const float kKept = 0.75;
#include "ways.glsl"
layout(set = 1, binding = 4) uniform sampler2D round_picture;
layout(set = 1, binding = 6) uniform samplerCube six_faces;
layout(location = 2) in vec3 v_look;            // kByPixel: from the eye to the place, in the cube's axes; else the place in the round picture
layout(location = 6) in vec3 v_normal;          // kByPixel: in the cube's axes

vec3 around()
{
    float way = view.cube_right.w;
    if (way == kByPixel) return textureLod(six_faces, reflect(normalize(v_look), normalize(v_normal)), 0.0).rgb * kKept;
    if (way == kByCorner) {
        vec2 p = v_look.xy * 2.0 - 1.0;
        float d = min(dot(p, p), 1.0);
        vec2 side = p * (2.0 * sqrt(1.0 - d));
        return textureLod(six_faces, view.cube_right.xyz * side.x + view.cube_down.xyz * side.y - view.cube_ahead.xyz * (1.0 - 2.0 * d), 0.0).rgb * kKept;
    }
    vec4 seen = textureLod(round_picture, v_look.xy, 0.0);      // it is there as far as its alpha says
    return seen.rgb * seen.a;
}
