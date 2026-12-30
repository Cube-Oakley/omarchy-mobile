#version 440
// OwlTerminal's background made clear, so the tile's glass shows behind the
// text as behind the other widgets: qmltermwidget fills every cell with its
// scheme's background and does not apply a scheme's opacity. Pixels near
// that colour fade out; text and its anti-aliased edges stay.
// Compiled to terminal-glass.frag.qsb with:
//   qsb --glsl "100 es,120,150" --hlsl 50 --msl 12 -o terminal-glass.frag.qsb terminal-glass.frag
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 key;           // the scheme's background
};
layout(binding = 1) uniform sampler2D source;

void main()
{
    vec4 p = texture(source, qt_TexCoord0);
    float shown = smoothstep(0.02, 0.18, distance(p.rgb, key.rgb));
    fragColor = vec4(p.rgb, 1.0) * shown * qt_Opacity;
}
