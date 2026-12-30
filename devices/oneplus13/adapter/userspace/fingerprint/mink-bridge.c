/* SPDX-License-Identifier: BSD-3-Clause
 * Native libqcomtee broker for the Bionic libminkdescriptor replacement.
 * For the isolated fingerprint/Gatekeeper/KeyMint lab only. Transport covers
 * buffers and remote objects; callbacks hosted by the Android client and
 * imported DMA-bufs are deliberately unsupported (fail, never fake success).
 * QTEE's storage listeners are provided separately by qtee_supplicant.
 * Build against libqcomtee and its tests/common.c, as qtee-bridge.c does.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <qcomtee_object.h>
#include "tests_private.h"
#include "mink-protocol.h"

#define OBJECTS 256
static struct qcomtee_object *root;

static unsigned keep(struct qcomtee_object **objects, struct qcomtee_object *obj)
{
	if (!obj) return 0;
	for (unsigned i = 1; i < OBJECTS; i++) {
		if (!objects[i]) { objects[i] = obj; return i; }
	}
	qcomtee_object_refs_dec(obj);
	return 0;
}

static void *serve(void *arg)
{
	int fd = (int)(intptr_t)arg;
	struct qcomtee_object *objects[OBJECTS] = { 0 };
	struct mink_wire rq, rp;
	while (!mink_read(fd, &rq, sizeof(rq))) {
		struct qcomtee_param p[MINK_MAX_ARGS] = { 0 };
		unsigned bi = mink_count(rq.counts, 0), bo = mink_count(rq.counts, 1);
		unsigned oi = mink_count(rq.counts, 2), oo = mink_count(rq.counts, 3);
		unsigned buffers = bi + bo, inputs = buffers + oi, n = inputs + oo;
		size_t bytes = 0;
		int broken = 0;
		if (rq.magic != MINK_MAGIC || (rq.counts >> 16) || n > MINK_MAX_ARGS)
			break;
		rp = rq;
		rp.result = QCOMTEE_ERROR_INVALID;
		if (rq.command == MINK_ENV && !rq.counts) {
			rp.object = keep(objects, test_get_client_env_object(root));
			rp.result = rp.object ? 0 : QCOMTEE_ERROR_UNAVAIL;
		} else if (rq.object && rq.object < OBJECTS && objects[rq.object]) {
			if (rq.command == MINK_RELEASE && !rq.counts) {
				qcomtee_object_refs_dec(objects[rq.object]);
				objects[rq.object] = NULL;
				rp.result = 0;
			} else if (rq.command == MINK_INVOKE && !(rq.op & 0x8000)) {
				for (unsigned i = 0; i < buffers; i++) {
					bytes += rq.value[i];
					if (bytes > MINK_MAX_BYTES) { broken = 1; break; }
					p[i].attr = i < bi ? QCOMTEE_UBUF_INPUT : QCOMTEE_UBUF_OUTPUT;
					p[i].ubuf.size = rq.value[i];
					p[i].ubuf.addr = calloc(1, rq.value[i] ? rq.value[i] : 1);
					if (!p[i].ubuf.addr || (i < bi && mink_read(fd, p[i].ubuf.addr, rq.value[i]))) {
						broken = 1; break;
					}
				}
				for (unsigned i = buffers; !broken && i < n; i++) {
					p[i].attr = i < inputs ? QCOMTEE_OBJREF_INPUT : QCOMTEE_OBJREF_OUTPUT;
					if (i < inputs) {
						unsigned id = rq.value[i];
						if (id >= OBJECTS || (id && !objects[id])) { broken = 1; break; }
						p[i].object = objects[id];
					}
				}
				if (!broken) {
					qcomtee_result_t result = QCOMTEE_ERROR_UNAVAIL;
					int ret = qcomtee_object_invoke(objects[rq.object], rq.op, p, n, &result);
					rp.result = ret ? QCOMTEE_ERROR_UNAVAIL : (int32_t)result;
					fprintf(stderr, "mink: object=%u op=%#x counts=%#x result=%d\n",
						rq.object, rq.op, rq.counts, rp.result);
					if (!rp.result) {
						for (unsigned i = bi; i < buffers; i++) {
							if (p[i].ubuf.size > rq.value[i]) broken = 1;
							rp.value[i] = p[i].ubuf.size;
						}
						for (unsigned i = inputs; i < n; i++) {
							rp.value[i] = keep(objects, p[i].object);
							if (p[i].object && !rp.value[i]) broken = 1;
						}
					}
				}
			}
		} else if (rq.command == MINK_INVOKE) {
			/* Invalid object: close, since its input buffers are unread. */
			broken = 1;
		}
		if (!broken) broken = mink_write(fd, &rp, sizeof(rp));
		if (!broken && !rp.result && rq.command == MINK_INVOKE)
			for (unsigned i = bi; i < buffers && !broken; i++)
				broken = mink_write(fd, p[i].ubuf.addr, rp.value[i]);
		for (unsigned i = 0; i < buffers; i++) free(p[i].ubuf.addr);
		if (broken) break;
	}
	for (unsigned i = 1; i < OBJECTS; i++)
		if (objects[i]) qcomtee_object_refs_dec(objects[i]);
	close(fd);
	return NULL;
}

int main(void)
{
	struct sockaddr_un address = { .sun_family = AF_UNIX, .sun_path = MINK_SOCKET };
	root = test_get_root();
	if (!root) return 1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	/* The containing directory must be private to the lab. */
	unlink(MINK_SOCKET);
	umask(0077);
	if (fd < 0 || bind(fd, (struct sockaddr *)&address, sizeof(address)) ||
	    chown(MINK_SOCKET, 0, 1000) || chmod(MINK_SOCKET, 0660) || listen(fd, 4)) {
		perror(MINK_SOCKET); return 1;
	}
	for (;;) {
		int client = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
		pthread_t thread;
		if (client < 0) { if (errno == EINTR) continue; return 1; }
		if (pthread_create(&thread, NULL, serve, (void *)(intptr_t)client)) close(client);
		else pthread_detach(thread);
	}
}
