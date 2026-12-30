#version 440
// The preview's lens shading, as the stills merge corrects it: each channel
// lifted by the gain map's value at that point of the frame (gain - 1 over
// MAX - 1, MAX = 8, as devices/oneplus13/scripts/camera/shading-map.py writes
// it). The preview is gamma encoded (about 2.2), so a linear gain g is
// g^(1/2.2) here; strength scales it, as the stills do in the dark.
// Compiled to preview-shading.frag.qsb with:
//   qsb --glsl "100 es,120,150" --hlsl 50 --msl 12 -o preview-shading.frag.qsb preview-shading.frag
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 frameRect;     // the frame's x, y, width, height in the item, 0..1
    float strength;
};
layout(binding = 1) uniform sampler2D source;
layout(binding = 2) uniform sampler2D gainMap;

void main()
{
    vec4 color = texture(source, qt_TexCoord0);
    vec2 at = (qt_TexCoord0 - frameRect.xy) / frameRect.zw;
    vec3 gain = 1.0 + texture(gainMap, clamp(at, 0.0, 1.0)).rgb * 7.0;
    color.rgb = min(color.rgb * pow(gain, vec3(strength / 2.2)), vec3(color.a));
    fragColor = color * qt_Opacity;
}
