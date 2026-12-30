/* SPDX-License-Identifier: MIT */
/* Stock-compatible signal ioctl lifecycle checks; no synthetic DSP responses. */
#include <pthread.h>

static int signal_call(int rpc, unsigned int op, unsigned int id, unsigned int value)
{
	struct fastrpc_ioctl_dspsignal signal = {
		.req = op, .signal_id = id, .timeout_usec = value,
	};
	struct fastrpc_ioctl_multimode_invoke invoke = {
		.req = FASTRPC_INVOKE_DSPSIGNAL, .invparam = (uintptr_t)&signal,
		.size = sizeof(signal),
	};
	return ioctl(rpc, FASTRPC_IOCTL_MULTIMODE_INVOKE, &invoke);
}

struct signal_waiter { int rpc, result, error; };
static void *signal_wait_thread(void *arg)
{
	struct signal_waiter *w = arg;
	w->result = signal_call(w->rpc, FASTRPC_DSPSIGNAL_WAIT, 7, UINT32_MAX);
	w->error = errno;
	return NULL;
}

static int signals_probe(int rpc)
{
	pthread_t thread;
	struct signal_waiter waiter = { .rpc = rpc };
#define SIGNAL_CHECK(op, id, value, expected) do { \
	errno = 0; \
	int rc = signal_call(rpc, op, id, value); \
	if ((expected) ? (rc != -1 || errno != (expected)) : rc != 0) { \
		fprintf(stderr, "signal op %u id %u returned %d errno %d, expected %d\n", \
			(unsigned)(op), (unsigned)(id), rc, errno, (expected)); return 1; \
	} \
} while (0)
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_CREATE, 1024, 0, EINVAL);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_CREATE, 7, 1, EINVAL);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_WAIT, 7, 0, ENOENT);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_CREATE, 7, 0, 0);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_CREATE, 7, 0, EEXIST);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_WAIT, 7, 0, ETIMEDOUT);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_WAIT, 7, 10000, ETIMEDOUT);
	if (pthread_create(&thread, NULL, signal_wait_thread, &waiter)) return 1;
	usleep(20000);
	int cancel = signal_call(rpc, FASTRPC_DSPSIGNAL_CANCEL_WAIT, 7, 0);
	pthread_join(thread, NULL);
	if (cancel || waiter.result != -1 || waiter.error != EINTR) {
		fprintf(stderr, "signal cancel/wait failed: %d %d %d\n",
			cancel, waiter.result, waiter.error); return 1;
	}
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_WAIT, 7, 0, EINTR);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_DESTROY, 7, 0, 0);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_DESTROY, 7, 0, ENOENT);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_CREATE, 7, 0, 0);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_WAIT, 7, 0, ETIMEDOUT);
	SIGNAL_CHECK(FASTRPC_DSPSIGNAL_DESTROY, 7, 0, 0);
#undef SIGNAL_CHECK
	puts("Signal create, timeout, cancellation, destroy and reuse PASS; DSP exchange untested");
	return 0;
}
