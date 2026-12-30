/* SPDX-License-Identifier: MIT
 * Lab probe for feature 64's lost 640x32 block (docs/camera-algorithms.md,
 * "Feature 64's bands, indoors"): stock GLES draws a 640x480 RGBA16F texture
 * whose texels encode their own row and column into an RGBA16F target
 * (default 1408x1040, the 20x output; the patch at X,Y), reads the patch
 * region back and reports the rows that do not match.
 *   aps-gl-patch-probe [W H X Y]
 */
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PW 640
#define PH 480

static uint16_t half(float f)
{
	union { float f; uint32_t u; } v = { f };
	const uint32_t sign = (v.u >> 16) & 0x8000, exponent = (v.u >> 23) & 0xff, mantissa = v.u & 0x7fffff;
	if (exponent < 113) return (uint16_t)sign;
	return (uint16_t)(sign | ((exponent - 112) << 10) | (mantissa >> 13));
}

static GLuint shader(GLenum type, const char *source)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &source, NULL);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { char log[512]; glGetShaderInfoLog(s, sizeof(log), NULL, log); fprintf(stderr, "shader: %s\n", log); }
	return s;
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	const int W = argc > 2 ? atoi(argv[1]) : 1408, H = argc > 2 ? atoi(argv[2]) : 1040;
	const int X = argc > 4 ? atoi(argv[3]) : 392, Y = argc > 4 ? atoi(argv[4]) : 392;
	EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (!eglInitialize(display, NULL, NULL)) { fprintf(stderr, "eglInitialize 0x%x\n", eglGetError()); return 1; }
	const EGLint attributes[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	EGLConfig config; EGLint count = 0;
	if (!eglChooseConfig(display, attributes, &config, 1, &count) || !count) { fprintf(stderr, "config\n"); return 1; }
	const EGLint surfaceAttributes[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	EGLSurface surface = eglCreatePbufferSurface(display, config, surfaceAttributes);
	const EGLint contextAttributes[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
	if (!eglMakeCurrent(display, surface, surface, context)) { fprintf(stderr, "makeCurrent 0x%x\n", eglGetError()); return 1; }
	printf("GL renderer %s, target %dx%d, patch at %d,%d\n", glGetString(GL_RENDERER), W, H, X, Y);

	uint16_t *texels = malloc((size_t)PW * PH * 8);
	for (int y = 0; y < PH; ++y)
		for (int x = 0; x < PW; ++x) {
			uint16_t *t = texels + ((size_t)y * PW + x) * 4;
			t[0] = half((y + 1) / 512.0f); t[1] = half((x + 1) / 1024.0f); t[2] = half(0.5f); t[3] = half(1.0f);
		}
	GLuint source, target, fbo;
	glGenTextures(1, &source);
	glBindTexture(GL_TEXTURE_2D, source);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, PW, PH, 0, GL_RGBA, GL_HALF_FLOAT, texels);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glGenTextures(1, &target);
	glBindTexture(GL_TEXTURE_2D, target);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, W, H);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
	printf("framebuffer status 0x%x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);

	const char *vs = "#version 300 es\nout vec2 uv;\nvoid main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));"
		" uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
	const char *fs = "#version 300 es\nprecision highp float;\nin vec2 uv;\nuniform sampler2D source;\nout vec4 color;\n"
		"void main() { color = texelFetch(source, ivec2(gl_FragCoord.xy) - ivec2(" "%d, %d), 0); }\n";
	/* APS_GL_PROCEDURAL=1: the shader makes the pattern itself (no upload) */
	const char *procedural = "#version 300 es\nprecision highp float;\nin vec2 uv;\nuniform sampler2D source;\nout vec4 color;\n"
		"void main() { ivec2 p = ivec2(gl_FragCoord.xy) - ivec2(%d, %d);"
		" color = vec4(float(p.y + 1) / 512.0, float(p.x + 1) / 1024.0, 0.5, 1.0); }\n";
	char fragment[512];
	snprintf(fragment, sizeof(fragment), getenv("APS_GL_PROCEDURAL") ? procedural : fs, X, Y);
	printf("pattern from %s\n", getenv("APS_GL_PROCEDURAL") ? "the shader" : "an uploaded texture");
	GLuint program = glCreateProgram();
	glAttachShader(program, shader(GL_VERTEX_SHADER, vs));
	glAttachShader(program, shader(GL_FRAGMENT_SHADER, fragment));
	glLinkProgram(program);
	glUseProgram(program);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, source);
	glUniform1i(glGetUniformLocation(program, "source"), 0);
	glViewport(X, Y, PW, PH);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();

	float *out = malloc((size_t)PW * PH * 16);
	glReadPixels(X, Y, PW, PH, GL_RGBA, GL_FLOAT, out);
	printf("GL error 0x%x\n", glGetError());
	FILE *dump = fopen("/data/local/omarchy-aps/gldump/gl-readback.bin", "wb");	/* the patch, RGBA float */
	if (dump) { fwrite(out, 16, (size_t)PW * PH, dump); fclose(dump); }
	int bad = 0, first = -1, runs = 0;
	for (int y = 0; y <= PH; ++y) {
		int rowBad = 0;
		for (int x = 0; y < PH && x < PW && !rowBad; ++x) {
			const float *p = out + ((size_t)y * PW + x) * 4;
			if (fabsf(p[0] - (y + 1) / 512.0f) > 0.002f || fabsf(p[1] - (x + 1) / 1024.0f) > 0.002f) {
				rowBad = 1;
				static int shown;
				if (shown++ < 3) printf("texel %d,%d: %.5f %.5f %.5f %.5f, want %.5f %.5f\n", x, y, p[0], p[1], p[2], p[3],
				                        (y + 1) / 512.0f, (x + 1) / 1024.0f);
			}
		}
		bad += rowBad;
		if (rowBad && first < 0) first = y;
		if (!rowBad && first >= 0) {
			const float *p = out + (size_t)first * PW * 4;
			if (runs++ < 8) printf("bad rows %d-%d (first texel %.4f %.4f)\n", first, y - 1, p[0], p[1]);
			first = -1;
		}
	}
	printf("patch rows wrong: %d of %d -> %s\n", bad, PH, bad ? "FAIL" : "pass");
	return bad != 0;
}
