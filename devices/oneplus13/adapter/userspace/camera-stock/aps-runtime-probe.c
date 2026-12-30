/* SPDX-License-Identifier: MIT
 * Probe actual EGL initialization or OpenCL GPU discovery in a separate
 * process. A library loading alone does not establish accelerator support.
 */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static void *load(const char *name)
{
	void *h = dlopen(name, RTLD_NOW | RTLD_LOCAL);
	if (!h)
		fprintf(stderr, "%s: %s\n", name, dlerror());
	return h;
}

static int gpu_layout_probe(void)
{
	void *h = load("libadreno_utils.so");
	if (!h) return 1;
	unsigned (*family)(void) = dlsym(h, "adreno_get_family_id");
	unsigned (*chip)(void) = dlsym(h, "_Z18adreno_get_chip_idv");
	unsigned (*revision)(void) = dlsym(h, "adreno_get_rev_id");
	if (!family || !chip || !revision) return 1;
	unsigned f = family(), c = chip(), r = revision();
	printf("Stock allocator layout identity: family=%u chip=0x%08x revision=0x%08x\n", f, c, r);
	return !f || !c || !r;
}

static int egl_probe(void)
{
	void *h = load("libEGL.so");
	if (!h)
		return 1;
	EGLDisplay (*getDisplay)(EGLNativeDisplayType) = dlsym(h, "eglGetDisplay");
	EGLBoolean (*initialize)(EGLDisplay, EGLint *, EGLint *) = dlsym(h, "eglInitialize");
	EGLint (*getError)(void) = dlsym(h, "eglGetError");
	const char *(*queryString)(EGLDisplay, EGLint) = dlsym(h, "eglQueryString");
	EGLBoolean (*terminate)(EGLDisplay) = dlsym(h, "eglTerminate");
	EGLBoolean (*chooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = dlsym(h, "eglChooseConfig");
	EGLSurface (*createSurface)(EGLDisplay, EGLConfig, const EGLint *) = dlsym(h, "eglCreatePbufferSurface");
	EGLContext (*createContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = dlsym(h, "eglCreateContext");
	EGLBoolean (*makeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = dlsym(h, "eglMakeCurrent");
	EGLBoolean (*destroyContext)(EGLDisplay, EGLContext) = dlsym(h, "eglDestroyContext");
	EGLBoolean (*destroySurface)(EGLDisplay, EGLSurface) = dlsym(h, "eglDestroySurface");
	if (!getDisplay || !initialize || !getError || !queryString || !terminate ||
	    !chooseConfig || !createSurface || !createContext || !makeCurrent || !destroyContext || !destroySurface)
		return 1;
	EGLDisplay display = getDisplay(EGL_DEFAULT_DISPLAY);
	EGLint major = 0, minor = 0;
	if (display == EGL_NO_DISPLAY || !initialize(display, &major, &minor)) {
		fprintf(stderr, "EGL initialization failed: 0x%x\n", getError());
		return 1;
	}
	const char *vendor = queryString(display, EGL_VENDOR);
	printf("EGL initialized: %d.%d vendor=%s\n",
	       major, minor, vendor ? vendor : "unknown");
	const EGLint attributes[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8,
		EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	const EGLint surfaceAttributes[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
	const EGLint contextAttributes[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLConfig config;
	EGLint count = 0;
	EGLSurface surface = EGL_NO_SURFACE;
	EGLContext context = EGL_NO_CONTEXT;
	int result = 1;
	if (!chooseConfig(display, attributes, &config, 1, &count) || !count)
		goto done;
	surface = createSurface(display, config, surfaceAttributes);
	if (surface == EGL_NO_SURFACE)
		goto done;
	context = createContext(display, config, EGL_NO_CONTEXT, contextAttributes);
	if (context == EGL_NO_CONTEXT || !makeCurrent(display, surface, surface, context))
		goto done;
	void *gl = load("libGLESv2.so");
	if (!gl)
		goto done;
	const GLubyte *(*getString)(GLenum) = dlsym(gl, "glGetString");
	void (*clearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = dlsym(gl, "glClearColor");
	void (*clear)(GLbitfield) = dlsym(gl, "glClear");
	void (*readPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *) = dlsym(gl, "glReadPixels");
	GLenum (*glError)(void) = dlsym(gl, "glGetError");
	if (!getString || !clearColor || !clear || !readPixels || !glError)
		goto done;
	const GLubyte *renderer = getString(GL_RENDERER);
	printf("GLES renderer=%s\n", renderer ? (const char *)renderer : "unknown");
	unsigned char pixel[4] = {0};
	clearColor(1, 0, 0, 1);
	clear(GL_COLOR_BUFFER_BIT);
	readPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
	GLenum error = glError();
	result = error != GL_NO_ERROR || pixel[0] != 255 || pixel[1] != 0 || pixel[2] != 0;
	printf("GLES readback: error=0x%x rgb=%u,%u,%u result=%s\n",
	       error, pixel[0], pixel[1], pixel[2], result ? "fail" : "pass");
done:
	if (result)
		fprintf(stderr, "EGL/GLES execution failed: EGL error=0x%x\n", getError());
	makeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	if (context != EGL_NO_CONTEXT)
		destroyContext(display, context);
	if (surface != EGL_NO_SURFACE)
		destroySurface(display, surface);
	terminate(display);
	return result;
}

static int opencl_execute(void *h, void *context, void *device)
{
	void *(*createQueue)(void *, void *, uint64_t, int32_t *) = dlsym(h, "clCreateCommandQueue");
	void *(*createBuffer)(void *, uint64_t, size_t, void *, int32_t *) = dlsym(h, "clCreateBuffer");
	void *(*createProgram)(void *, uint32_t, const char **, const size_t *, int32_t *) = dlsym(h, "clCreateProgramWithSource");
	int32_t (*buildProgram)(void *, uint32_t, void *const *, const char *, void (*)(void *, void *), void *) = dlsym(h, "clBuildProgram");
	void *(*createKernel)(void *, const char *, int32_t *) = dlsym(h, "clCreateKernel");
	int32_t (*setArg)(void *, uint32_t, size_t, const void *) = dlsym(h, "clSetKernelArg");
	int32_t (*enqueueKernel)(void *, void *, uint32_t, const size_t *, const size_t *, const size_t *, uint32_t, void *const *, void **) = dlsym(h, "clEnqueueNDRangeKernel");
	int32_t (*readBuffer)(void *, void *, uint32_t, size_t, size_t, void *, uint32_t, void *const *, void **) = dlsym(h, "clEnqueueReadBuffer");
	int32_t (*releaseKernel)(void *) = dlsym(h, "clReleaseKernel");
	int32_t (*releaseProgram)(void *) = dlsym(h, "clReleaseProgram");
	int32_t (*releaseBuffer)(void *) = dlsym(h, "clReleaseMemObject");
	int32_t (*releaseQueue)(void *) = dlsym(h, "clReleaseCommandQueue");
	if (!createQueue || !createBuffer || !createProgram || !buildProgram || !createKernel ||
	    !setArg || !enqueueKernel || !readBuffer || !releaseKernel || !releaseProgram ||
	    !releaseBuffer || !releaseQueue)
		return 1;
	const char *source = "__kernel void aps_probe(__global uint *a) {"
		"size_t i = get_global_id(0); a[i] = a[i] * 3u + 1u; }";
	uint32_t values[64];
	for (uint32_t i = 0; i < 64; i++)
		values[i] = i;
	void *queue = NULL, *buffer = NULL, *program = NULL, *kernel = NULL;
	int32_t status = 0;
	int result = 1;
	const char *stage = "queue";
	queue = createQueue(context, device, 0, &status);
	if (!queue || status)
		goto done;
	stage = "buffer";
	buffer = createBuffer(context, 1u | 32u, sizeof(values), values, &status);
	if (!buffer || status)
		goto done;
	stage = "program";
	program = createProgram(context, 1, &source, NULL, &status);
	if (!program || status)
		goto done;
	stage = "build";
	status = buildProgram(program, 1, &device, NULL, NULL, NULL);
	if (status)
		goto done;
	stage = "kernel";
	kernel = createKernel(program, "aps_probe", &status);
	if (!kernel || status)
		goto done;
	stage = "argument";
	status = setArg(kernel, 0, sizeof(buffer), &buffer);
	if (status)
		goto done;
	stage = "execute";
	size_t global = 64;
	status = enqueueKernel(queue, kernel, 1, NULL, &global, NULL, 0, NULL, NULL);
	if (status)
		goto done;
	stage = "readback";
	status = readBuffer(queue, buffer, 1, 0, sizeof(values), values, 0, NULL, NULL);
	if (status)
		goto done;
	stage = "verify";
	result = 0;
	for (uint32_t i = 0; i < 64; i++)
		if (values[i] != i * 3 + 1)
			result = 1;
done:
	printf("OpenCL execution: stage=%s status=%d result=%s\n", stage, status, result ? "fail" : "pass");
	if (kernel) releaseKernel(kernel);
	if (program) releaseProgram(program);
	if (buffer) releaseBuffer(buffer);
	if (queue) releaseQueue(queue);
	return result;
}

struct cl_job { void *library, *context, *device; int failed; };
static void *opencl_parallel(void *argument)
{
	struct cl_job *job = argument;
	for (unsigned i = 0; i < 4; i++)
		job->failed |= opencl_execute(job->library, job->context, job->device);
	return NULL;
}

static int opencl_probe(int parallel)
{
	// OpenCL's scalar/opaque C ABI; no dependency on an installed OpenCL SDK.
	typedef struct _cl_platform_id *Platform;
	typedef struct _cl_device_id *Device;
	void *h = load("libOpenCL.so");
	if (!h)
		return 1;
	int32_t (*getPlatforms)(uint32_t, Platform *, uint32_t *) = dlsym(h, "clGetPlatformIDs");
	int32_t (*getDevices)(Platform, uint64_t, uint32_t, Device *, uint32_t *) = dlsym(h, "clGetDeviceIDs");
	void *(*createContext)(const intptr_t *, uint32_t, const Device *,
		void (*)(const char *, const void *, size_t, void *), void *, int32_t *) = dlsym(h, "clCreateContext");
	int32_t (*releaseContext)(void *) = dlsym(h, "clReleaseContext");
	if (!getPlatforms || !getDevices || !createContext || !releaseContext)
		return 1;
	Platform platforms[16];
	uint32_t count = 0;
	int32_t status = getPlatforms(16, platforms, &count);
	printf("OpenCL platform discovery: status=%d count=%u\n", status, count);
	if (status || !count || count > 16)
		return 1;
	uint32_t executed = 0;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t devices = 0;
		status = getDevices(platforms[i], UINT64_C(1) << 2, 0, NULL, &devices);
		printf("OpenCL GPU discovery: platform=%u status=%d count=%u\n", i, status, devices);
		if (!status && devices) {
			Device device;
			status = getDevices(platforms[i], UINT64_C(1) << 2, 1, &device, NULL);
			if (status)
				continue;
			void *context = createContext(NULL, 1, &device, NULL, NULL, &status);
			printf("OpenCL GPU context: status=%d created=%s\n", status, context ? "yes" : "no");
			if (context) {
				if (!status && !parallel && !opencl_execute(h, context, device))
					++executed;
				if (!status && parallel) {
					void *second = createContext(NULL, 1, &device, NULL, NULL, &status);
					if (second && !status) {
						struct cl_job jobs[2] = {{h, context, device, 0}, {h, second, device, 0}};
						pthread_t workers[2];
						unsigned started = 0;
						for (; started < 2; started++)
							if (pthread_create(&workers[started], NULL, opencl_parallel, &jobs[started])) break;
						for (unsigned j = 0; j < started; j++) pthread_join(workers[j], NULL);
						if (started == 2 && !jobs[0].failed && !jobs[1].failed) {
							++executed;
							puts("OpenCL two-context test: all 512 arithmetic samples PASS");
						}
					}
					if (second) releaseContext(second);
				}
				releaseContext(context);
			}
		}
	}
	puts("OpenCL camera-buffer sharing and stock algorithm kernels are untested");
	return executed ? 0 : 1;
}

static int fastrpc_probe(void)
{
	void *h = load("libcdsprpc.so");
	if (!h)
		return 1;
	int (*control)(uint32_t, void *, uint32_t) = dlsym(h, "remote_handle_control");
	if (!control)
		return 1;
	const uint32_t attributes[] = { 1, 6, 257 };
	for (unsigned int i = 0; i < sizeof(attributes) / sizeof(attributes[0]); i++) {
		/* Qualcomm remote.h: remote_dsp_capability, DSPRPC_GET_DSP_INFO. */
		struct { uint32_t domain, attribute, capability; } cap = { 3, attributes[i], 0 };
		int rc = control(2, &cap, sizeof(cap));
		printf("FastRPC CDSP attribute %u: rc=0x%x value=%u (0x%x)\n",
		       cap.attribute, rc, cap.capability, cap.capability);
		/* 257 is an optional driver error-code capability, not a DSP feature. */
		if (rc && cap.attribute != 257)
			return 1;
	}
	puts("FastRPC library capability transport PASS; no inference tested");
	return 0;
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	if (argc == 2 && !strcmp(argv[1], "--gpu-layout"))
		return gpu_layout_probe();
	if (argc == 2 && !strcmp(argv[1], "--egl"))
		return egl_probe();
	if (argc == 2 && !strcmp(argv[1], "--opencl"))
		return opencl_probe(0);
	if (argc == 2 && !strcmp(argv[1], "--opencl-contexts"))
		return opencl_probe(1);
	if (argc == 2 && !strcmp(argv[1], "--fastrpc"))
		return fastrpc_probe();
	fprintf(stderr, "usage: aps-runtime-probe --gpu-layout|--egl|--opencl|--opencl-contexts|--fastrpc\n");
	return 2;
}
