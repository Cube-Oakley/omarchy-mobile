// SPDX-License-Identifier: BSD-3-Clause
/*
 * fp-ta-load: load a legacy QSEECom trusted app (the fingerprint TA,
 * uff_gx) into QTEE through mainline's qcomtee driver and libqcomtee, the
 * way stock's libQSEEComAPI does: client environment -> the QSEECom
 * compatibility app loader (UID 122) -> lookupTA, else loadFromRegion
 * (the ELF in a QTEE memory object: an inline buffer this large is refused).
 * It sends the app nothing; it reports the result and releases the app.
 *
 *   fp-ta-load NAME [ELF]
 *
 * Built against quic-teec's tests/common.c (root object, client
 * environment, service lookup). The ELF is the split image (.mdt and
 * .bNN) with each segment at its program header's offset.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qcomtee_object.h>
#include "tests_private.h"

#define QSEECOM_COMPAT_APP_LOADER_UID 122
#define OP_LOAD_FROM_REGION 0
#define OP_LOAD_FROM_BUFFER 1
#define OP_LOOKUP_TA 2

static char *read_all(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n);
	if (buf && fread(buf, 1, n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*size = n;
	return buf;
}

int main(int argc, char **argv)
{
	struct qcomtee_object *root, *env, *loader, *app = QCOMTEE_OBJECT_NULL;
	struct qcomtee_param p[4];
	qcomtee_result_t result;
	const char *name;
	size_t size;
	char *elf;
	int ret = 1;

	if (argc < 2) {
		fprintf(stderr, "usage: %s NAME [ELF]\n", argv[0]);
		return 2;
	}
	name = argv[1];

	root = test_get_root();
	if (root == QCOMTEE_OBJECT_NULL)
		return 1;
	env = test_get_client_env_object(root);
	if (env == QCOMTEE_OBJECT_NULL)
		goto out_root;
	loader = test_get_service_object(env, QSEECOM_COMPAT_APP_LOADER_UID);
	if (loader == QCOMTEE_OBJECT_NULL)
		goto out_env;

	p[0].attr = QCOMTEE_UBUF_INPUT;
	p[0].ubuf.addr = (void *)name;
	p[0].ubuf.size = strlen(name);
	p[1].attr = QCOMTEE_OBJREF_OUTPUT;
	if (!qcomtee_object_invoke(loader, OP_LOOKUP_TA, p, 2, &result) &&
	    result == QCOMTEE_OK) {
		printf("lookupTA %s: already loaded\n", name);
		app = p[1].object;
	} else {
		printf("lookupTA %s: result %u\n", name, result);
		if (argc < 3)
			goto out_loader;
		struct qcomtee_object *mo;

		elf = read_all(argv[2], &size);
		if (!elf) {
			perror(argv[2]);
			goto out_loader;
		}
		if (qcomtee_memory_object_alloc(size, root, &mo)) {
			printf("memory object of %zu bytes: allocation failed\n", size);
			free(elf);
			goto out_loader;
		}
		memcpy(qcomtee_memory_object_addr(mo), elf, size);
		free(elf);
		/* Buffers in, then objects in, then objects out. */
		p[0].attr = QCOMTEE_UBUF_INPUT;
		p[0].ubuf.addr = (void *)name;
		p[0].ubuf.size = strlen(name);
		p[1].attr = QCOMTEE_OBJREF_INPUT;
		p[1].object = mo;
		p[2].attr = QCOMTEE_OBJREF_OUTPUT;
		ret = qcomtee_object_invoke(loader, OP_LOAD_FROM_REGION, p, 3, &result);
		/* Donated to QTEE, which keeps its own reference. */
		qcomtee_memory_object_release(mo);
		if (ret) {
			printf("loadFromRegion: invoke failed\n");
			ret = 1;
			goto out_loader;
		}
		printf("loadFromRegion %s (%zu bytes): result %u\n", name, size, result);
		if (result != QCOMTEE_OK) {
			ret = 1;
			goto out_loader;
		}
		app = p[2].object;
	}
	printf("app object %s\n", app == QCOMTEE_OBJECT_NULL ? "missing" : "obtained");
	ret = app == QCOMTEE_OBJECT_NULL;
	qcomtee_object_refs_dec(app);
out_loader:
	qcomtee_object_refs_dec(loader);
out_env:
	qcomtee_object_refs_dec(env);
out_root:
	qcomtee_object_refs_dec(root);
	return ret;
}
