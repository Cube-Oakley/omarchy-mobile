#version 440
// The viewfinder in the photo's filter: each pixel's colour through the
// filter's affine matrix (rgb' = colorMatrix * (rgb, 1)), as the saved photo
// gets it (CameraSession.colorFilter).
// Compiled to preview-filter.frag.qsb with:
//   qsb --glsl "100 es,120,150" --hlsl 50 --msl 12 -o preview-filter.frag.qsb preview-filter.frag
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    mat4 colorMatrix;
};
layout(binding = 1) uniform sampler2D source;

void main()
{
    vec4 color = texture(source, qt_TexCoord0);
    vec3 rgb = color.a > 0.0 ? color.rgb / color.a : color.rgb;
    rgb = clamp((colorMatrix * vec4(rgb, 1.0)).rgb, 0.0, 1.0);
    fragColor = vec4(rgb * color.a, color.a) * qt_Opacity;
}
