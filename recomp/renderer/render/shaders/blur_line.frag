#version 460
// A bell curve along a line, up to three deviations each way, two texels a look.
layout(location = 0) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D from;
layout(push_constant) uniform Push {
    vec2 along;                         // one texel
    float deviation;                    // texels; 0: the picture as it is, at the size of the one drawn into
} u;
float bell(float x) { return exp(-0.5 * x * x / (u.deviation * u.deviation)); }
layout(location = 0) out vec4 o_color;
void main()
{
    vec3 c = textureLod(from, uv, 0.0).rgb;
    float sum = 1.0;
    int last = int(ceil(u.deviation * 3.0));
    for (int i = 1; i <= last; i += 2) {
        float a = bell(float(i)), b = i < last ? bell(float(i + 1)) : 0.0;
        vec2 to = u.along * (float(i) + b / (a + b));
        c += (textureLod(from, uv + to, 0.0).rgb + textureLod(from, uv - to, 0.0).rgb) * (a + b);
        sum += 2.0 * (a + b);
    }
    o_color = vec4(c / sum, 1.0);
}
