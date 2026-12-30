#version 440
// A two-plane YUV frame (NV12, or NV21 with swapChroma) to RGB: full-range
// BT.601 (JFIF), as camera stacks deliver it. The luma plane is an R8
// texture, the interleaved chroma a GR88 one at half size.
// Compiled to yuv.frag.qsb with:
//   qsb --glsl "100 es,120,150" --hlsl 50 --msl 12 -o yuv.frag.qsb yuv.frag
layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float swapChroma;
};
layout(binding = 1) uniform sampler2D luma;
layout(binding = 2) uniform sampler2D chroma;

void main()
{
    float y = texture(luma, texCoord).r;
    vec2 c = texture(chroma, texCoord).rg;
    vec2 uv = mix(c, c.yx, swapChroma) - 0.5;
    vec3 rgb = vec3(y + 1.402 * uv.y,
                    y - 0.344136 * uv.x - 0.714136 * uv.y,
                    y + 1.772 * uv.x);
    fragColor = vec4(clamp(rgb, 0.0, 1.0), 1.0) * qt_Opacity;
}
