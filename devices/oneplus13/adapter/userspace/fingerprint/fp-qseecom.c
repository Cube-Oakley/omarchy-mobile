/* SPDX-License-Identifier: BSD-3-Clause
 * libQSEEComAPI.so for the fingerprint lab: the four calls stock's
 * fingerprint HAL makes (QSEECom_start_app, QSEECom_send_cmd,
 * QSEECom_send_modified_cmd, QSEECom_shutdown_app), forwarded to
 * qtee-bridge over its socket (fp-qtee-protocol.h), which runs them in QTEE
 * through mainline's qcomtee. Stock's library needs /dev/smcinvoke,
 * Qualcomm's driver, which mainline does not have.
 *
 * Each started app is one connection. The shared buffer the HAL builds its
 * commands in (handle->ion_sbuffer) is ordinary memory here; requests and
 * responses travel over the socket, and a modified command's dma-bufs go
 * along as descriptors.
 *
 * Bionic resolves the libc calls at runtime. Build like the Pixel's shims
 * (AArch64, no host libc; errno and stdio are left alone, their ABIs
 * differ from glibc's):
 *   aarch64-linux-gnu-gcc -std=gnu11 -O2 -Wall -shared -fPIC -nostdlib \
 *     -fno-stack-protector -U_FORTIFY_SOURCE -mno-outline-atomics \
 *     -Wl,-soname,libQSEEComAPI.so -o libQSEEComAPI.so fp-qseecom.c \
 *     -L LIBS -lc
 * where LIBS holds the runtime's system/lib64/libc.so.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "fp-qtee-protocol.h"

/* Stock's public handle: the HAL only touches ion_sbuffer. */
struct QSEECom_handle {
	unsigned char *ion_sbuffer;
};

struct QSEECom_ion_fd_data {
	int32_t fd;
	uint32_t cmd_buf_offset;
};

struct QSEECom_ion_fd_info {
	struct QSEECom_ion_fd_data data[FPQ_MAX_FDS];
};

struct fpq_handle {
	struct QSEECom_handle pub;	/* first: the HAL's view */
	int sock;
	uint32_t sb_size;
	pthread_mutex_t lock;		/* zeroed: a normal mutex in Bionic */
	char name[64];
};

static void say(const char *fmt, ...)
{
	char line[256];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n > (int)sizeof(line) - 2)
		n = sizeof(line) - 2;
	line[n++] = '\n';
	write(2, line, n);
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

/* A request, with descriptors alongside when there are any. */
static int send_request(int sock, const struct fpq_request *rq, const int *fds, int nfds)
{
	char control[CMSG_SPACE(sizeof(int) * FPQ_MAX_FDS)];
	struct iovec iov = { (void *)rq, sizeof(*rq) };
	struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };

	if (nfds) {
		struct cmsghdr *c;

		memset(control, 0, sizeof(control));
		msg.msg_control = control;
		msg.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
		c = CMSG_FIRSTHDR(&msg);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int) * nfds);
		memcpy(CMSG_DATA(c), fds, sizeof(int) * nfds);
	}
	return sendmsg(sock, &msg, MSG_NOSIGNAL) == (ssize_t)sizeof(*rq) ? 0 : -1;
}

int QSEECom_start_app(struct QSEECom_handle **clnt_handle, const char *path,
		      const char *fname, uint32_t sb_size)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	struct fpq_request rq = { .op = FPQ_START, .sb_size = sb_size };
	struct fpq_reply rp;
	struct fpq_handle *h;
	void *sbuf;

	if (!clnt_handle || !fname || sb_size > FPQ_MAX_BUFFER)
		return -1;
	h = calloc(1, sizeof(*h));
	if (!h || posix_memalign(&sbuf, 4096, sb_size ? sb_size : 4096)) {
		free(h);
		return -1;
	}
	memset(sbuf, 0, sb_size ? sb_size : 4096);
	h->pub.ion_sbuffer = sbuf;
	h->sb_size = sb_size;
	snprintf(h->name, sizeof(h->name), "%s", fname);
	snprintf(rq.path, sizeof(rq.path), "%s", path ? path : "");
	snprintf(rq.name, sizeof(rq.name), "%s", fname);
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", FPQ_SOCKET);
	h->sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (h->sock < 0 || connect(h->sock, (struct sockaddr *)&addr, sizeof(addr)) ||
	    send_request(h->sock, &rq, NULL, 0) || read_full(h->sock, &rp, sizeof(rp)) ||
	    rp.status) {
		say("QSEECom: starting %s failed (bridge at %s)", fname, FPQ_SOCKET);
		if (h->sock >= 0)
			close(h->sock);
		free(sbuf);
		free(h);
		return -1;
	}
	say("QSEECom: %s started, shared buffer %u bytes", fname, sb_size);
	*clnt_handle = &h->pub;
	return 0;
}

int QSEECom_shutdown_app(struct QSEECom_handle **handle)
{
	struct fpq_request rq = { .op = FPQ_SHUTDOWN };
	struct fpq_handle *h;
	struct fpq_reply rp;

	if (!handle || !*handle)
		return -1;
	h = (struct fpq_handle *)*handle;
	pthread_mutex_lock(&h->lock);
	if (!send_request(h->sock, &rq, NULL, 0))
		read_full(h->sock, &rp, sizeof(rp));
	close(h->sock);
	pthread_mutex_unlock(&h->lock);
	say("QSEECom: %s shut down", h->name);
	free(h->pub.ion_sbuffer);
	free(h);
	*handle = NULL;
	return 0;
}

static int send_cmd(struct QSEECom_handle *handle, void *send_buf, uint32_t sbuf_len,
		    void *rcv_buf, uint32_t rbuf_len, const struct QSEECom_ion_fd_info *ifd)
{
	struct fpq_request rq = { .op = FPQ_SEND, .req_len = sbuf_len, .rsp_len = rbuf_len };
	struct fpq_handle *h = (struct fpq_handle *)handle;
	int fds[FPQ_MAX_FDS], nfds = 0, ret = -1;
	struct fpq_reply rp;

	if (!h || !send_buf || !rcv_buf || sbuf_len > FPQ_MAX_BUFFER || rbuf_len > FPQ_MAX_BUFFER)
		return -1;
	for (int i = 0; ifd && i < FPQ_MAX_FDS; i++) {
		if (ifd->data[i].fd <= 0)
			continue;
		fds[nfds] = ifd->data[i].fd;
		rq.offsets[nfds++] = ifd->data[i].cmd_buf_offset;
	}
	rq.nfds = nfds;
	pthread_mutex_lock(&h->lock);
	if (send_request(h->sock, &rq, fds, nfds) || write_full(h->sock, send_buf, sbuf_len) ||
	    write_full(h->sock, rcv_buf, rbuf_len) || read_full(h->sock, &rp, sizeof(rp)))
		goto out;
	if (rp.req_len && (rp.req_len != sbuf_len || rp.rsp_len != rbuf_len ||
			   read_full(h->sock, send_buf, sbuf_len) ||
			   read_full(h->sock, rcv_buf, rbuf_len)))
		goto out;
	ret = rp.status ? -1 : 0;
	if (ret)
		say("QSEECom: %s command failed (%d)", h->name, rp.status);
out:
	pthread_mutex_unlock(&h->lock);
	return ret;
}

int QSEECom_send_cmd(struct QSEECom_handle *handle, void *send_buf, uint32_t sbuf_len,
		     void *rcv_buf, uint32_t rbuf_len)
{
	return send_cmd(handle, send_buf, sbuf_len, rcv_buf, rbuf_len, NULL);
}

int QSEECom_send_modified_cmd(struct QSEECom_handle *handle, void *send_buf, uint32_t sbuf_len,
			      void *resp_buf, uint32_t rbuf_len,
			      struct QSEECom_ion_fd_info *ifd_data)
{
	return send_cmd(handle, send_buf, sbuf_len, resp_buf, rbuf_len, ifd_data);
}
