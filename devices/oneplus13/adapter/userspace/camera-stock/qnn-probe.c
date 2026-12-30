// SPDX-License-Identifier: MIT
// Execute a known graph through the original camera QNN backend. No CPU fallback.
#include <QnnInterface.h>
#include <QnnOpDef.h>
#include <dlfcn.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

static void log_message(const char *fmt, QnnLog_Level_t level, uint64_t time, va_list args)
{
	(void)time;
	fprintf(stderr, "QNN[%d]: ", level);
	vfprintf(stderr, fmt, args);
	fputc('\n', stderr);
}

static bool check(Qnn_ErrorHandle_t error, const char *stage)
{
	printf("%s: %" PRIu64 "\n", stage, (uint64_t)error);
	return error == QNN_SUCCESS;
}

static Qnn_Tensor_t tensor(const char *name, Qnn_TensorType_t type,
			   uint32_t *dimensions, void *data, uint32_t bytes)
{
	Qnn_Tensor_t t = QNN_TENSOR_INIT;
	t.v1.name = name;
	t.v1.type = type;
	t.v1.dataType = QNN_DATATYPE_UFIXED_POINT_8;
	t.v1.quantizeParams.encodingDefinition = QNN_DEFINITION_DEFINED;
	t.v1.quantizeParams.quantizationEncoding = QNN_QUANTIZATION_ENCODING_SCALE_OFFSET;
	t.v1.quantizeParams.scaleOffsetEncoding.scale = 1.0f;
	t.v1.quantizeParams.scaleOffsetEncoding.offset = 0;
	t.v1.rank = 4;
	t.v1.dimensions = dimensions;
	t.v1.memType = QNN_TENSORMEMTYPE_RAW;
	t.v1.clientBuf.data = data;
	t.v1.clientBuf.dataSize = bytes;
	return t;
}

int main(int argc, char **argv)
{
	bool compute = argc == 2 && !strcmp(argv[1], "--add");
	bool interrupt = argc == 2 && !strcmp(argv[1], "--interrupt");
	if (argc != 2 || (!compute && !interrupt && strcmp(argv[1], "--init"))) {
		fprintf(stderr, "usage: qnn-probe --init|--add|--interrupt\n");
		return 2;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	const char *core_dir = getenv("QNN_CORE_DIR");
	if (core_dir) {
		struct rlimit limit = {512ULL * 1024 * 1024, 512ULL * 1024 * 1024};
		if (strncmp(core_dir, "/data/local/omarchy-aps/qnn-core.", 33) ||
		    chdir(core_dir) || setrlimit(RLIMIT_CORE, &limit) || prctl(PR_SET_DUMPABLE, 1)) {
			perror("private core capture setup"); return 1;
		}
	}
	// Stock QNN's exit callbacks can close a dependent library while returning
	// into QNN itself. Keep its code mapped until process exit; API-owned graph,
	// device, backend and logger resources are still explicitly released below.
	void *library = dlopen("/odm/lib64/libQnnHtp.so", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
	if (!library) { fprintf(stderr, "QNN load: %s\n", dlerror()); return 1; }
	Qnn_ErrorHandle_t (*providers)(const QnnInterface_t ***, uint32_t *) =
		dlsym(library, "QnnInterface_getProviders");
	const QnnInterface_t **list = NULL;
	const QNN_INTERFACE_VER_TYPE *api = NULL;
	uint32_t count = 0;
	Qnn_LogHandle_t logger = NULL;
	Qnn_BackendHandle_t backend = NULL;
	Qnn_DeviceHandle_t device = NULL;
	Qnn_ContextHandle_t context = NULL;
	Qnn_GraphHandle_t graph = NULL;
	int result = 1;
	if (!providers || !check(providers(&list, &count), "getProviders") || !list || count > 16)
		goto done;
	for (uint32_t i = 0; i < count; ++i) {
		const QnnInterface_t *p = list[i];
		if (!p) continue;
		printf("provider: %s backend=%u core=%u.%u.%u backendApi=%u.%u.%u\n",
		       p->providerName ? p->providerName : "(unnamed)", p->backendId,
		       p->apiVersion.coreApiVersion.major, p->apiVersion.coreApiVersion.minor,
		       p->apiVersion.coreApiVersion.patch, p->apiVersion.backendApiVersion.major,
		       p->apiVersion.backendApiVersion.minor, p->apiVersion.backendApiVersion.patch);
		if (p->backendId == 6 && p->apiVersion.coreApiVersion.major == QNN_API_VERSION_MAJOR &&
		    p->apiVersion.coreApiVersion.minor >= QNN_API_VERSION_MINOR)
			api = &p->QNN_INTERFACE_VER_NAME;
	}
	if (!api) { fputs("No compatible HTP provider\n", stderr); goto done; }
#define REQUIRE(name) if (!api->name) { fputs("Missing QNN " #name "\n", stderr); goto done; }
	REQUIRE(backendGetBuildId); REQUIRE(logCreate); REQUIRE(logFree);
	REQUIRE(backendCreate); REQUIRE(backendFree); REQUIRE(deviceCreate); REQUIRE(deviceFree);
	REQUIRE(contextCreate); REQUIRE(contextFree); REQUIRE(graphCreate); REQUIRE(graphAddNode);
	REQUIRE(tensorCreateGraphTensor); REQUIRE(graphFinalize); REQUIRE(graphExecute);
#undef REQUIRE
	const char *build = NULL;
	if (!check(api->backendGetBuildId(&build), "backendGetBuildId")) goto done;
	printf("stock HTP build: %s\n", build ? build : "(missing)");
	if (!check(api->logCreate(log_message, QNN_LOG_LEVEL_VERBOSE, &logger), "logCreate")) goto done;
	if (!check(api->backendCreate(logger, NULL, &backend), "backendCreate")) goto done;
	if (!check(api->deviceCreate(logger, NULL, &device), "deviceCreate")) goto done;
	if (interrupt) {
		/* Deliberately skip QNN's userspace teardown. Last-close must release
		 * the interrupted DSP listener without retaining the process maps. */
		sleep(1);
		puts("QNN interruption probe: initialized; terminating with SIGTERM");
		raise(SIGTERM);
		_exit(99);
	}
	if (!compute) { result = 0; goto done; }
	if (!check(api->contextCreate(backend, device, NULL, &context), "contextCreate")) goto done;
	if (!check(api->graphCreate(context, "omarchy_add_probe", NULL, &graph), "graphCreate")) goto done;
	uint32_t dimensions[] = {1, 4, 4, 4};
	uint8_t a[64], b[64], output[64];
	Qnn_Tensor_t inputs[] = {
		tensor("a", QNN_TENSOR_TYPE_APP_WRITE, dimensions, NULL, 0),
		tensor("b", QNN_TENSOR_TYPE_APP_WRITE, dimensions, NULL, 0),
	};
	Qnn_Tensor_t out = tensor("sum", QNN_TENSOR_TYPE_APP_READ, dimensions, NULL, 0);
	if (!check(api->tensorCreateGraphTensor(graph, &inputs[0]), "tensor a") ||
	    !check(api->tensorCreateGraphTensor(graph, &inputs[1]), "tensor b") ||
	    !check(api->tensorCreateGraphTensor(graph, &out), "tensor sum")) goto done;
	Qnn_OpConfig_t op = QNN_OPCONFIG_INIT;
	op.v1.name = "add";
	op.v1.packageName = QNN_OP_PACKAGE_NAME_QTI_AISW;
	op.v1.typeName = QNN_OP_ELEMENT_WISE_ADD;
	op.v1.numOfInputs = 2;
	op.v1.inputTensors = inputs;
	op.v1.numOfOutputs = 1;
	op.v1.outputTensors = &out;
	if (!check(api->graphAddNode(graph, op), "graphAddNode")) goto done;
	if (!check(api->graphFinalize(graph, NULL, NULL), "graphFinalize")) goto done;
	inputs[0].v1.clientBuf = (Qnn_ClientBuffer_t){a, sizeof(a)};
	inputs[1].v1.clientBuf = (Qnn_ClientBuffer_t){b, sizeof(b)};
	out.v1.clientBuf = (Qnn_ClientBuffer_t){output, sizeof(output)};
	for (unsigned iteration = 0; iteration < 3; ++iteration) {
		for (unsigned i = 0; i < 64; ++i) {
			a[i] = (i * 7 + iteration * 13) % 96;
			b[i] = (i * 3 + iteration * 29) % 96;
			output[i] = 255; // Every expected sum is below 192.
		}
		if (!check(api->graphExecute(graph, inputs, 2, &out, 1, NULL, NULL), "graphExecute")) goto done;
		for (unsigned i = 0; i < 64; ++i) {
			unsigned expected = a[i] + b[i];
			if (output[i] != expected) {
				fprintf(stderr, "iteration %u element %u: got %u expected %u\n",
					iteration, i, output[i], expected); goto done;
			}
		}
		printf("HTP add iteration %u: all 64 outputs exact\n", iteration);
	}
	result = 0;
done:
	// Destroy in ownership order, keeping logging and the provider library live.
	if (context && !check(api->contextFree(context, NULL), "contextFree")) result = 1;
	if (device && !check(api->deviceFree(device), "deviceFree")) result = 1;
	if (backend && !check(api->backendFree(backend), "backendFree")) result = 1;
	if (logger && !check(api->logFree(logger), "logFree")) result = 1;
	if (core_dir) {
		FILE *maps = fopen("/proc/self/maps", "r");
		char line[1024];
		while (maps && fgets(line, sizeof(line), maps))
			if (strstr(line, "libQnn") || strstr(line, "libcdsprpc"))
				printf("QNN mapping before dlclose: %s", line);
		if (maps) fclose(maps);
	}
	if (dlclose(library)) { fprintf(stderr, "QNN close: %s\n", dlerror()); result = 1; }
	if (!result) puts(compute ? "QNN HTP numerical add and cleanup PASS" : "QNN HTP initialization and cleanup PASS; no inference");
	return result;
}
