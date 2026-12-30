// SPDX-License-Identifier: BSD-3-Clause
/*
 * qtee-bridge: stock's libQSEEComAPI calls (start an app, send it a command,
 * shut it down), served on a Unix socket for the fingerprint lab's chroot
 * (fp-qseecom.c) and carried out in QTEE through mainline's qcomtee and
 * libqcomtee, as Qualcomm's QSEECom compatibility layer does them:
 *
 * - start: client environment -> the QSEECom compatibility app loader
 *   (UID 122) -> lookupTA(name), else loadFromRegion(name, the ELF in a
 *   memory object) -> the app's IQSEEComCompat object;
 * - send: IQSEEComCompat sendRequest (op 0): request and response in, both
 *   back out, the embedded-buffer offsets and the app's ELF class, and up
 *   to four memory objects (a modified command's dma-bufs, copied in and
 *   back out around the call);
 * - shut down: release the app object.
 *
 *   qtee-bridge [-s SOCKET] FIRMWARE-DIR
 *
 * Apps load from FIRMWARE-DIR/NAME.elf, or from stock's split image there
 * (NAME.mdt plus NAME.b00...: each segment at its program header's offset).
 * The socket is created mode 0666 in a directory the lab bind-mounts.
 * One thread per connection; logs go to stderr.
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <qcomtee_object.h>
#include <qcomtee_object_types.h>
#include "tests_private.h"
#include "fp-qtee-protocol.h"

#define QSEECOM_COMPAT_APP_LOADER_UID	122
#define OP_LOAD_FROM_REGION		0
#define OP_LOOKUP_TA			2
#define OP_SEND_REQUEST			0

static const char *firmware_dir;
static struct qcomtee_object *root, *loader;
static pthread_mutex_t loader_lock = PTHREAD_MUTEX_INITIALIZER;

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int read_full(int fd, void *buf, size_t len)
{
	for (size_t done = 0; done < len;) {
		ssize_t n = read(fd, (char *)buf + done, len - done);

		if (n <= 0)
			return -1;
		done += n;
	}
	return 0;
}

static int write_full(int fd, const void *buf, size_t len)
{
	for (size_t done = 0; done < len;) {
		ssize_t n = write(fd, (const char *)buf + done, len - done);

		if (n <= 0)
			return -1;
		done += n;
	}
	return 0;
}

static char *read_file(const char *path, size_t *size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	char *buf = NULL;

	if (fd < 0)
		return NULL;
	if (!fstat(fd, &st) && (buf = malloc(st.st_size ? st.st_size : 1)) &&
	    read_full(fd, buf, st.st_size)) {
		free(buf);
		buf = NULL;
	}
	*size = st.st_size;
	close(fd);
	return buf;
}

/* NAME.elf, or the split image rebuilt: segment N from NAME.bNN at p_offset. */
static char *load_elf(const char *name, size_t *size)
{
	char path[512];
	size_t mdt_size, total = 0;
	char *mdt, *elf;
	Elf64_Ehdr *eh;
	Elf64_Phdr *ph;

	snprintf(path, sizeof(path), "%s/%s.elf", firmware_dir, name);
	elf = read_file(path, size);
	if (elf)
		return elf;
	snprintf(path, sizeof(path), "%s/%s.mdt", firmware_dir, name);
	mdt = read_file(path, &mdt_size);
	if (!mdt)
		return NULL;
	eh = (Elf64_Ehdr *)mdt;
	if (mdt_size < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG) ||
	    eh->e_ident[EI_CLASS] != ELFCLASS64 ||
	    eh->e_phoff + (size_t)eh->e_phnum * sizeof(*ph) > mdt_size) {
		free(mdt);
		return NULL;
	}
	ph = (Elf64_Phdr *)(mdt + eh->e_phoff);
	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_offset + ph[i].p_filesz > total)
			total = ph[i].p_offset + ph[i].p_filesz;
	if (total < mdt_size)
		total = mdt_size;
	elf = calloc(1, total);
	if (!elf) {
		free(mdt);
		return NULL;
	}
	memcpy(elf, mdt, mdt_size);
	for (int i = 0; i < eh->e_phnum; i++) {
		size_t seg_size;
		char *seg;

		if (!ph[i].p_filesz)
			continue;
		snprintf(path, sizeof(path), "%s/%s.b%02d", firmware_dir, name, i);
		seg = read_file(path, &seg_size);
		if (!seg)
			continue;	/* the hash segment lives in the .mdt */
		memcpy(elf + ph[i].p_offset, seg,
		       seg_size < ph[i].p_filesz ? seg_size : ph[i].p_filesz);
		free(seg);
	}
	free(mdt);
	*size = total;
	return elf;
}

/* The app's ELF class, from the first bytes of NAME.elf or NAME.mdt */
static int elf_is64(const char *name)
{
	unsigned char ident[EI_NIDENT];
	const char *ext[] = { "elf", "mdt" };
	char path[512];

	for (int i = 0; i < 2; i++) {
		int fd;

		snprintf(path, sizeof(path), "%s/%s.%s", firmware_dir, name, ext[i]);
		fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		i = read_full(fd, ident, sizeof(ident));
		close(fd);
		return !i && ident[EI_CLASS] == ELFCLASS64;
	}
	return 0;
}

static struct qcomtee_object *start_app(const char *name)
{
	struct qcomtee_object *app = QCOMTEE_OBJECT_NULL, *mo;
	struct qcomtee_param p[3];
	qcomtee_result_t result;
	size_t size;
	char *elf;

	pthread_mutex_lock(&loader_lock);
	p[0].attr = QCOMTEE_UBUF_INPUT;
	p[0].ubuf.addr = (void *)name;
	p[0].ubuf.size = strlen(name);
	p[1].attr = QCOMTEE_OBJREF_OUTPUT;
	if (!qcomtee_object_invoke(loader, OP_LOOKUP_TA, p, 2, &result) &&
	    result == QCOMTEE_OK) {
		logf_("%s: already loaded", name);
		app = p[1].object;
		goto out;
	}
	elf = load_elf(name, &size);
	if (!elf) {
		logf_("%s: no image in %s", name, firmware_dir);
		goto out;
	}
	if (qcomtee_memory_object_alloc(size, root, &mo)) {
		logf_("%s: no memory object of %zu bytes", name, size);
		free(elf);
		goto out;
	}
	memcpy(qcomtee_memory_object_addr(mo), elf, size);
	free(elf);
	p[0].attr = QCOMTEE_UBUF_INPUT;
	p[0].ubuf.addr = (void *)name;
	p[0].ubuf.size = strlen(name);
	p[1].attr = QCOMTEE_OBJREF_INPUT;
	p[1].object = mo;
	p[2].attr = QCOMTEE_OBJREF_OUTPUT;
	if (qcomtee_object_invoke(loader, OP_LOAD_FROM_REGION, p, 3, &result))
		logf_("%s: loadFromRegion invoke failed", name);
	else if (result != QCOMTEE_OK)
		logf_("%s: loadFromRegion result %d", name, (int)result);
	else
		app = p[2].object;
	/* Donated: QTEE keeps its own reference while it needs one. */
	qcomtee_memory_object_release(mo);
	if (app != QCOMTEE_OBJECT_NULL)
		logf_("%s: loaded (%zu bytes)", name, size);
out:
	pthread_mutex_unlock(&loader_lock);
	return app;
}

static int send_request(struct qcomtee_object *app, int is64, const struct fpq_request *rq,
			char *req, char *rsp, const int *fds, int nfds)
{
	struct qcomtee_object *mo[FPQ_MAX_FDS] = { 0 };
	void *map[FPQ_MAX_FDS] = { 0 };
	size_t map_size[FPQ_MAX_FDS] = { 0 };
	uint32_t is64_val = is64;
	struct qcomtee_param p[10];
	qcomtee_result_t result;
	int ret = -EIO, i;

	/* A modified command's dma-bufs: QTEE memory objects holding copies. */
	for (i = 0; i < nfds; i++) {
		off_t len = lseek(fds[i], 0, SEEK_END);

		if (len <= 0) {
			ret = -EINVAL;
			goto out;
		}
		map_size[i] = len;
		map[i] = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fds[i], 0);
		if (map[i] == MAP_FAILED) {
			map[i] = NULL;
			ret = -errno;
			goto out;
		}
		if (qcomtee_memory_object_alloc(len, root, &mo[i])) {
			mo[i] = NULL;
			ret = -ENOMEM;
			goto out;
		}
		memcpy(qcomtee_memory_object_addr(mo[i]), map[i], len);
	}

	p[0].attr = QCOMTEE_UBUF_INPUT;
	p[0].ubuf.addr = req;
	p[0].ubuf.size = rq->req_len;
	p[1].attr = QCOMTEE_UBUF_INPUT;
	p[1].ubuf.addr = rsp;
	p[1].ubuf.size = rq->rsp_len;
	p[2].attr = QCOMTEE_UBUF_INPUT;
	p[2].ubuf.addr = (void *)rq->offsets;
	p[2].ubuf.size = nfds * sizeof(uint32_t);
	p[3].attr = QCOMTEE_UBUF_INPUT;
	p[3].ubuf.addr = &is64_val;
	p[3].ubuf.size = sizeof(is64_val);
	p[4].attr = QCOMTEE_UBUF_OUTPUT;
	p[4].ubuf.addr = req;
	p[4].ubuf.size = rq->req_len;
	p[5].attr = QCOMTEE_UBUF_OUTPUT;
	p[5].ubuf.addr = rsp;
	p[5].ubuf.size = rq->rsp_len;
	for (i = 0; i < FPQ_MAX_FDS; i++) {
		p[6 + i].attr = QCOMTEE_OBJREF_INPUT;
		p[6 + i].object = mo[i] ? mo[i] : QCOMTEE_OBJECT_NULL;
	}
	if (qcomtee_object_invoke(app, OP_SEND_REQUEST, p, 10, &result)) {
		logf_("sendRequest: invoke failed");
		goto out;
	}
	ret = result == QCOMTEE_OK ? 0 : -(int)result;
	if (ret)
		logf_("sendRequest: result %d", (int)result);
	for (i = 0; i < nfds; i++)
		memcpy(map[i], qcomtee_memory_object_addr(mo[i]), map_size[i]);
out:
	for (i = 0; i < FPQ_MAX_FDS; i++) {
		if (mo[i])
			qcomtee_memory_object_release(mo[i]);
		if (map[i])
			munmap(map[i], map_size[i]);
	}
	return ret;
}

/* One request, with any dma-buf descriptors passed alongside it. */
static int recv_request(int sock, struct fpq_request *rq, int *fds, int *nfds)
{
	char control[CMSG_SPACE(sizeof(int) * FPQ_MAX_FDS)];
	struct iovec iov = { rq, sizeof(*rq) };
	struct msghdr msg = {
		.msg_iov = &iov, .msg_iovlen = 1,
		.msg_control = control, .msg_controllen = sizeof(control),
	};
	struct cmsghdr *c;
	ssize_t n;

	*nfds = 0;
	n = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC | MSG_WAITALL);
	if (n != sizeof(*rq))
		return -1;
	for (c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
			int count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);

			memcpy(fds, CMSG_DATA(c), count * sizeof(int));
			*nfds = count;
		}
	}
	rq->path[sizeof(rq->path) - 1] = rq->name[sizeof(rq->name) - 1] = '\0';
	return 0;
}

static void *serve(void *arg)
{
	int sock = (int)(long)arg, fds[FPQ_MAX_FDS], nfds, is64 = 0, i;
	struct qcomtee_object *app = QCOMTEE_OBJECT_NULL;
	char name[64] = "";
	char *req = NULL, *rsp = NULL;
	struct fpq_request rq;
	struct fpq_reply rp;

	while (!recv_request(sock, &rq, fds, &nfds)) {
		memset(&rp, 0, sizeof(rp));
		switch (rq.op) {
		case FPQ_START:
			if (app != QCOMTEE_OBJECT_NULL || !rq.name[0] || strchr(rq.name, '/')) {
				rp.status = -EINVAL;
				break;
			}
			snprintf(name, sizeof(name), "%s", rq.name);
			app = start_app(name);
			is64 = elf_is64(name);
			rp.status = app == QCOMTEE_OBJECT_NULL ? -ENOENT : 0;
			break;
		case FPQ_SEND:
			if (rq.req_len > FPQ_MAX_BUFFER || rq.rsp_len > FPQ_MAX_BUFFER ||
			    (unsigned int)nfds != rq.nfds || app == QCOMTEE_OBJECT_NULL) {
				rp.status = -EINVAL;
				break;
			}
			req = realloc(req, rq.req_len + 1);
			rsp = realloc(rsp, rq.rsp_len + 1);
			if (!req || !rsp || read_full(sock, req, rq.req_len) ||
			    read_full(sock, rsp, rq.rsp_len))
				goto out;
			rp.status = send_request(app, is64, &rq, req, rsp, fds, nfds);
			rp.req_len = rq.req_len;
			rp.rsp_len = rq.rsp_len;
			break;
		case FPQ_SHUTDOWN:
			qcomtee_object_refs_dec(app);
			app = QCOMTEE_OBJECT_NULL;
			logf_("%s: shut down", name);
			break;
		default:
			rp.status = -EINVAL;
		}
		for (i = 0; i < nfds; i++)
			close(fds[i]);
		if (write_full(sock, &rp, sizeof(rp)) ||
		    (rq.op == FPQ_SEND && rp.req_len &&
		     (write_full(sock, req, rp.req_len) || write_full(sock, rsp, rp.rsp_len))))
			break;
	}
out:
	if (app != QCOMTEE_OBJECT_NULL) {
		qcomtee_object_refs_dec(app);
		logf_("%s: released (client gone)", name);
	}
	free(req);
	free(rsp);
	close(sock);
	return NULL;
}

int main(int argc, char **argv)
{
	const char *socket_path = FPQ_SOCKET;
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	struct qcomtee_object *env;
	int opt, srv;

	while ((opt = getopt(argc, argv, "s:")) != -1) {
		if (opt != 's')
			goto usage;
		socket_path = optarg;
	}
	if (optind != argc - 1)
		goto usage;
	firmware_dir = argv[optind];
	signal(SIGPIPE, SIG_IGN);

	root = test_get_root();
	if (root == QCOMTEE_OBJECT_NULL)
		return 1;
	env = test_get_client_env_object(root);
	if (env == QCOMTEE_OBJECT_NULL)
		return 1;
	loader = test_get_service_object(env, QSEECOM_COMPAT_APP_LOADER_UID);
	if (loader == QCOMTEE_OBJECT_NULL)
		return 1;

	srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);
	unlink(socket_path);
	if (srv < 0 || bind(srv, (struct sockaddr *)&addr, sizeof(addr)) ||
	    chmod(socket_path, 0666) || listen(srv, 8)) {
		perror(socket_path);
		return 1;
	}
	logf_("qtee-bridge: serving %s, apps from %s", socket_path, firmware_dir);
	for (;;) {
		int c = accept4(srv, NULL, NULL, SOCK_CLOEXEC);
		pthread_t t;

		if (c < 0)
			continue;
		if (pthread_create(&t, NULL, serve, (void *)(long)c))
			close(c);
		else
			pthread_detach(t);
	}
usage:
	fprintf(stderr, "usage: %s [-s SOCKET] FIRMWARE-DIR\n", argv[0]);
	return 2;
}
