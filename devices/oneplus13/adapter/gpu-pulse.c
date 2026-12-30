/* gpu-pulse [MS]: a trivial GPU job every 16 ms for MS milliseconds (1500),
 * each waited for through its fence.
 *
 * The app launcher runs it beside each app it starts (device.json
 * "launchGpuPulse"). On the OnePlus 13 (Adreno 830, msm, Mesa freedreno) an
 * app's first frame, submitted while the GPU is otherwise idle, can complete
 * about a second late: its fence signals only after ~1 s, unless other GPU
 * work is in flight, and the compositor shows a window only once that fence
 * signals, so the camera opened a second late (October 16; the first fence
 * measured 980-1010 ms against 2.5 ms with any other client submitting, and
 * the same with this pulse). The cause is below Mesa (every fence of the job
 * already reads signalled in msm's debugfs while the sync file waits): another
 * process waiting on a fence of its own gets it signalled at once, and jobs
 * without that wait did not help. A 16x16 clear: microseconds of GPU time.
 *
 * Loads the graphics libraries at runtime (the desktop's own Mesa, from the
 * caller's environment).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define LOAD(lib, name) \
	__typeof__(&name) p_##name = dlsym(lib, #name); \
	if (!p_##name) \
		return 1;

static double now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
	const double duration = argc > 1 ? atof(argv[1]) : 1500;
	int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	void *gbm = dlopen("libgbm.so.1", RTLD_NOW | RTLD_LOCAL);
	void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
	void *gles = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
	if (fd < 0 || !gbm || !egl || !gles)
		return 1;
	void *(*create_gbm)(int) = dlsym(gbm, "gbm_create_device");
	LOAD(egl, eglGetProcAddress);
	LOAD(egl, eglInitialize);
	LOAD(egl, eglBindAPI);
	LOAD(egl, eglChooseConfig);
	LOAD(egl, eglCreateContext);
	LOAD(egl, eglMakeCurrent);
	PFNEGLCREATESYNCKHRPROC create_sync = (PFNEGLCREATESYNCKHRPROC)p_eglGetProcAddress("eglCreateSyncKHR");
	PFNEGLDESTROYSYNCKHRPROC destroy_sync = (PFNEGLDESTROYSYNCKHRPROC)p_eglGetProcAddress("eglDestroySyncKHR");
	PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_fence =
		(PFNEGLDUPNATIVEFENCEFDANDROIDPROC)p_eglGetProcAddress("eglDupNativeFenceFDANDROID");
	PFNEGLGETPLATFORMDISPLAYEXTPROC platform_display =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC)p_eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (!create_gbm || !platform_display || !create_sync || !destroy_sync || !dup_fence)
		return 1;
	EGLDisplay display = platform_display(EGL_PLATFORM_GBM_KHR, create_gbm(fd), NULL);
	EGLint major, minor, count;
	const EGLint config_attrs[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
	const EGLint context_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLConfig config;
	if (!p_eglInitialize(display, &major, &minor) || !p_eglBindAPI(EGL_OPENGL_ES_API) ||
	    !p_eglChooseConfig(display, config_attrs, &config, 1, &count) || !count)
		return 1;
	EGLContext context = p_eglCreateContext(display, config, EGL_NO_CONTEXT, context_attrs);
	if (!p_eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
		return 1;
	LOAD(gles, glGenTextures);
	LOAD(gles, glBindTexture);
	LOAD(gles, glTexImage2D);
	LOAD(gles, glGenFramebuffers);
	LOAD(gles, glBindFramebuffer);
	LOAD(gles, glFramebufferTexture2D);
	LOAD(gles, glClearColor);
	LOAD(gles, glClear);
	LOAD(gles, glFlush);
	GLuint texture, framebuffer;
	p_glGenTextures(1, &texture);
	p_glBindTexture(GL_TEXTURE_2D, texture);
	p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	p_glGenFramebuffers(1, &framebuffer);
	p_glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	const double end = now_ms() + duration;
	for (int n = 0; now_ms() < end; n++) {
		p_glClearColor((n & 1) ? 1.0f : 0.0f, 0, 0, 1);
		p_glClear(GL_COLOR_BUFFER_BIT);
		EGLSyncKHR sync = create_sync(display, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
		p_glFlush();
		const int fence = dup_fence(display, sync);
		if (fence >= 0) {
			struct pollfd p = { fence, POLLIN, 0 };
			poll(&p, 1, 100);
			close(fence);
		}
		destroy_sync(display, sync);
		usleep(16000);
	}
	return 0;
}
