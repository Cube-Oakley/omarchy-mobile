/* aps-load: does OPLUS's APS core load in the camera lab? dlopen each named
 * library (default libAlgoInterface.so) and look up its entry points. */
#include <dlfcn.h>
#include <stdio.h>

static const char *syms[] = { "createClient", "destroyClient", "transact", "setOnTransactCallback",
			      "setRequestActionCallback", "ApsAlgoFuncEntry", "APSProcessCaptureFrames",
			      "captureCreateClient", "addPreviewFrameToAPS", NULL };

int main(int argc, char **argv)
{
	const char *def[] = { "libAlgoInterface.so", NULL };
	const char **libs = argc > 1 ? (const char **)argv + 1 : def;

	for (; *libs; libs++) {
		void *h = dlopen(*libs, RTLD_NOW | RTLD_GLOBAL);
		if (!h) {
			printf("%s: %s\n", *libs, dlerror());
			continue;
		}
		printf("%s: loaded\n", *libs);
		for (const char **s = syms; *s; s++)
			if (dlsym(h, *s))
				printf("  %s\n", *s);
	}
	return 0;
}
