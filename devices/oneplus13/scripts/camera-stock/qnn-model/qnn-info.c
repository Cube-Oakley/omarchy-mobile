/* qnn-info BINARY: a QNN context binary's graphs and their tensors (name,
 * type, shape, quantization), through the runtime's libQnnSystem.so. Lab
 * diagnostic for stock's hybrid RAW models. */
#include <System/QnnSystemInterface.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

static void tensors(const char *kind, uint32_t count, const Qnn_Tensor_t *list)
{
	for (uint32_t i = 0; i < count; i++) {
		const Qnn_TensorV1_t *t = &list[i].v1;
		printf("  %s %s type=0x%x dims=", kind, t->name, t->dataType);
		for (uint32_t d = 0; d < t->rank; d++) printf("%s%u", d ? "x" : "", t->dimensions[d]);
		if (t->quantizeParams.encodingDefinition == QNN_DEFINITION_DEFINED &&
		    t->quantizeParams.quantizationEncoding == QNN_QUANTIZATION_ENCODING_SCALE_OFFSET)
			printf(" scale=%g offset=%d", t->quantizeParams.scaleOffsetEncoding.scale,
			       t->quantizeParams.scaleOffsetEncoding.offset);
		printf("\n");
	}
}

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	FILE *f = fopen(argv[1], "rb");
	if (!f) return 1;
	fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
	void *buffer = malloc(size);
	if (fread(buffer, 1, size, f) != (size_t)size) return 1;
	void *lib = dlopen("libQnnSystem.so", RTLD_NOW);
	if (!lib) { printf("dlopen: %s\n", dlerror()); return 1; }
	typeof(QnnSystemInterface_getProviders) *get = dlsym(lib, "QnnSystemInterface_getProviders");
	const QnnSystemInterface_t **providers; uint32_t n = 0;
	if (!get || get(&providers, &n) || !n) { printf("no system interface\n"); return 1; }
	const QNN_SYSTEM_INTERFACE_VER_TYPE *api = &providers[0]->QNN_SYSTEM_INTERFACE_VER_NAME;
	QnnSystemContext_Handle_t context;
	if (api->systemContextCreate(&context)) { printf("systemContextCreate failed\n"); return 1; }
	const QnnSystemContext_BinaryInfo_t *info; Qnn_ContextBinarySize_t infoSize = 0;
	Qnn_ErrorHandle_t e = api->systemContextGetBinaryInfo(context, buffer, size, &info, &infoSize);
	if (e) { printf("getBinaryInfo failed: %lu\n", (unsigned long)e); return 1; }
	uint32_t graphs = info->version == QNN_SYSTEM_CONTEXT_BINARY_INFO_VERSION_1 ? info->contextBinaryInfoV1.numGraphs
		: info->contextBinaryInfoV2.numGraphs;
	const QnnSystemContext_GraphInfo_t *g = info->version == QNN_SYSTEM_CONTEXT_BINARY_INFO_VERSION_1 ?
		info->contextBinaryInfoV1.graphs : info->contextBinaryInfoV2.graphs;
	printf("binary info version %d, %u graphs\n", info->version, graphs);
	for (uint32_t i = 0; i < graphs; i++) {
		const QnnSystemContext_GraphInfoV1_t *v = &g[i].graphInfoV1;
		printf("graph %s (info version %d)\n", v->graphName, g[i].version);
		tensors("in", v->numGraphInputs, v->graphInputs);
		tensors("out", v->numGraphOutputs, v->graphOutputs);
	}
	return 0;
}
