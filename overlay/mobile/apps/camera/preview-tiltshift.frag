#version 440
// The viewfinder in Tilt-shift, as the photo comes out (TiltShift::apply()):
// sharp across the band, blurred more with the distance from it (over a
// quarter of the picture), the colours more saturated, a little more
// contrast.
// Compiled to preview-tiltshift.frag.qsb with:
//   qsb --glsl "100 es,120,150" --hlsl 50 --msl 12 -o preview-tiltshift.frag.qsb preview-tiltshift.frag
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float center;		// the band's centre, 0..1 down
    float halfWidth;	// half its height, 0..1
    vec2 texel;		// a pixel of the picture, in 0..1
};
layout(binding = 1) uniform sampler2D source;

void main()
{
    float d = max(0.0, abs(qt_TexCoord0.y - center) - halfWidth);
    float a = smoothstep(0.0, 0.25, d);
    vec4 sum = texture(source, qt_TexCoord0);
    float n = 1.0;
    if (a > 0.0) {
        // A disc of samples (a golden-angle spiral), up to 3% of the width
        float radius = a * 0.03 / texel.x;
        for (int i = 0; i < 16; i++) {
            float t = float(i) + 0.5;
            float angle = t * 2.39996;
            vec2 offset = vec2(cos(angle), sin(angle)) * radius * sqrt(t / 16.0) * texel;
            sum += texture(source, qt_TexCoord0 + offset);
            n += 1.0;
        }
    }
    vec4 color = sum / n;
    vec3 rgb = color.a > 0.0 ? color.rgb / color.a : color.rgb;
    float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    rgb = clamp((luma + (rgb - luma) * 1.25 - 0.5) * 1.06 + 0.5, 0.0, 1.0);
    fragColor = vec4(rgb * color.a, color.a) * qt_Opacity;
}
