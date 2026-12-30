#version 440
// The viewfinder's two-plane YUV frames (yuv.frag): a textured quad.
// Compiled to yuv.vert.qsb with:
//   qsb -b --glsl "100 es,120,150" --hlsl 50 --msl 12 -o yuv.vert.qsb yuv.vert
// (-b: the batchable variant the scene graph asks for too)
layout(location = 0) in vec4 qt_VertexPosition;
layout(location = 1) in vec2 qt_VertexTexCoord;
layout(location = 0) out vec2 texCoord;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float swapChroma;
};

void main()
{
    texCoord = qt_VertexTexCoord;
    gl_Position = qt_Matrix * qt_VertexPosition;
}
