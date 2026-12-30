/* SPDX-License-Identifier: BSD-3-Clause
 * The QSEECom bridge's socket protocol, shared by qtee-bridge.c (the daemon,
 * on libqcomtee) and fp-qseecom.c (stock's libQSEEComAPI.so calls, in the
 * fingerprint lab's Bionic chroot). One connection per started app: the
 * app lives until FPQ_SHUTDOWN or the connection closes.
 *
 *   FPQ_START:    request (path, name, sb_size)        -> reply
 *   FPQ_SEND:     request, req_len bytes, rsp_len bytes -> reply, then the
 *                 request and response buffers as the app left them; with
 *                 nfds, the dma-bufs ride along (SCM_RIGHTS) and offsets[]
 *                 says where in the request their addresses go
 *   FPQ_SHUTDOWN: request                               -> reply
 */
#ifndef FP_QTEE_PROTOCOL_H
#define FP_QTEE_PROTOCOL_H

#include <stdint.h>

#define FPQ_SOCKET		"/run/omarchy-qtee/qseecom.sock"
#define FPQ_MAX_FDS		4
#define FPQ_MAX_BUFFER		(8u << 20)

enum { FPQ_START = 1, FPQ_SEND = 2, FPQ_SHUTDOWN = 3 };

struct fpq_request {
	uint32_t op;
	uint32_t sb_size;
	uint32_t req_len;
	uint32_t rsp_len;
	uint32_t nfds;
	uint32_t offsets[FPQ_MAX_FDS];
	char path[128];
	char name[64];
};

struct fpq_reply {
	int32_t status;		/* 0, or a negative errno / QTEE result */
	uint32_t req_len;
	uint32_t rsp_len;
};

#endif
