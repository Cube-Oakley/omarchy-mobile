#version 440
// AppMorph's shape in one pass: the app's picture, cropped to cover a
// rounded rectangle, over the surface colour. (Quickshell's
// ClippingRectangle drew it through two layers, made again at each size the
// shape passed through: 100-200 MB of GPU buffers for one open, freed a
// second or two later in the middle of the next one, October 21.)
// Compiled to morph.frag.qsb with:
//   qsb --glsl "100 es,120,150" --hlsl 50 --msl 12 -o morph.frag.qsb morph.frag
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec2 pixels;        // the shape's size, in device pixels
    float corner;       // its corner radius, in device pixels
    float shown;        // how far the picture has come in, 0..1
    vec4 surface;       // the colour under it, premultiplied
    vec4 crop;          // the picture's part shown: x0, y0, x1, y1 in 0..1
};
layout(binding = 1) uniform sampler2D source;

void main()
{
    vec2 p = (qt_TexCoord0 - 0.5) * pixels;
    float r = min(corner, min(pixels.x, pixels.y) * 0.5);
    vec2 q = abs(p) - (pixels * 0.5 - vec2(r));
    float outside = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
    float inside = clamp(0.5 - outside, 0.0, 1.0);
    vec4 picture = texture(source, mix(crop.xy, crop.zw, qt_TexCoord0)) * shown;
    fragColor = (picture + surface * (1.0 - picture.a)) * inside * qt_Opacity;
}
