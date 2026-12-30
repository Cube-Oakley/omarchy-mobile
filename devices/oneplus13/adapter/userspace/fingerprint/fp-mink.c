/* SPDX-License-Identifier: BSD-3-Clause
 * Lab-only Bionic libminkdescriptor: stock Gatekeeper/KeyMint's two imports
 * forwarded to mink-bridge. Build like fp-qseecom.c (-nostdlib, Bionic libc).
 * No fabricated Gatekeeper tokens, credentials, or successful TEE results.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/un.h>
#include <time.h>
#include "mink-protocol.h"

typedef struct object Object;
typedef union argument Arg;
typedef int32_t (*Invoke)(void *, uint32_t, Arg *, uint32_t);
struct object { Invoke invoke; void *context; };
union argument { struct { void *ptr; size_t size; } b; Object o; };
struct remote { unsigned id, refs; size_t timeout, interval; };
#define INVALID 2
#define UNAVAIL (-96)
#define BUSY (-99)
#define RETAIN 65534
#define RELEASE 65535
static pthread_mutex_t lock; /* zero is Bionic's normal mutex initializer */
static int channel = -1, connected;
static int32_t invoke(void *, uint32_t, Arg *, uint32_t);

static uint64_t milliseconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int fail(void)
{
	if (channel >= 0) close(channel);
	channel = -1;
	return UNAVAIL;
}
static int exchange(struct mink_wire *w, Arg *args)
{
	struct mink_wire response;
	unsigned bi = mink_count(w->counts, 0), bo = mink_count(w->counts, 1);
	if (channel < 0 || mink_write(channel, w, sizeof(*w))) return fail();
	for (unsigned i = 0; i < bi; i++)
		if (mink_write(channel, args[i].b.ptr, w->value[i])) return fail();
	if (mink_read(channel, &response, sizeof(response)) || response.magic != MINK_MAGIC ||
	    response.command != w->command || response.counts != w->counts) return fail();
	if (!response.result) {
		for (unsigned i = bi; i < bi + bo; i++) {
			if (response.value[i] > w->value[i] ||
			    mink_read(channel, args[i].b.ptr, response.value[i])) return fail();
			args[i].b.size = response.value[i];
		}
	}
	*w = response;
	return response.result;
}
static int wrap(unsigned id, size_t timeout, size_t interval, Object *out)
{
	*out = (Object){0};
	if (!id) return 0;
	struct remote *r = calloc(1, sizeof(*r));
	if (!r) return fail();
	*r = (struct remote){id, 1, timeout, interval};
	*out = (Object){invoke, r};
	return 0;
}
static int32_t invoke(void *context, uint32_t op, Arg *args, uint32_t counts)
{
	struct remote *r = context;
	struct mink_wire w = { .magic = MINK_MAGIC, .command = MINK_INVOKE,
		.object = r->id, .op = op, .counts = counts };
	unsigned method = op & 65535;
	unsigned bi = mink_count(counts, 0), bo = mink_count(counts, 1);
	unsigned oi = mink_count(counts, 2), oo = mink_count(counts, 3);
	unsigned buffers = bi + bo, inputs = buffers + oi, total = inputs + oo;
	size_t bytes = 0;
	int result = INVALID;
	if ((counts >> 16) || (total && !args)) return INVALID;
	pthread_mutex_lock(&lock);
	if (method == RETAIN || method == RELEASE) {
		if (counts) goto out;
		result = 0;
		if (method == RETAIN) r->refs++;
		else if (!--r->refs) {
			w.command = MINK_RELEASE;
			result = exchange(&w, NULL);
			free(r);
		}
		goto out;
	}
	if (op & 0x8000) goto out;
	for (unsigned i = 0; i < buffers; i++) {
		if (args[i].b.size > MINK_MAX_BYTES ||
		    (args[i].b.size && !args[i].b.ptr)) goto out;
		bytes += args[i].b.size;
		if (bytes > MINK_MAX_BYTES) goto out;
		w.value[i] = args[i].b.size;
	}
	for (unsigned i = buffers; i < inputs; i++) {
		if (!args[i].o.invoke) w.value[i] = 0;
		else if (args[i].o.invoke == invoke && args[i].o.context)
			w.value[i] = ((struct remote *)args[i].o.context)->id;
		else goto out; /* A client callback needs a reverse transport. */
	}
	for (unsigned i = inputs; i < total; i++) args[i].o = (Object){0};
	uint64_t until = milliseconds() + r->timeout;
	do {
		struct mink_wire request = w;
		result = exchange(&request, args);
		if (result != BUSY || milliseconds() >= until) { w = request; break; }
		struct timespec delay = {r->interval / 1000, (r->interval % 1000) * 1000000};
		nanosleep(&delay, NULL);
	} while (1);
	if (!result) {
		for (unsigned i = inputs; i < total; i++) {
			result = wrap(w.value[i], r->timeout, r->interval, &args[i].o);
			if (result) {
				for (unsigned j = inputs; j < i; j++) {
					free(args[j].o.context); args[j].o = (Object){0};
				}
				break;
			}
		}
	}
out:
	pthread_mutex_unlock(&lock);
	return result;
}

int TZCom_getClientEnvObject(Object *out)
{
	struct mink_wire w = { .magic = MINK_MAGIC, .command = MINK_ENV };
	struct sockaddr_un address = { .sun_family = AF_UNIX, .sun_path = MINK_SOCKET };
	int result;
	*out = (Object){0};
	pthread_mutex_lock(&lock);
	if (!connected) {
		connected = 1;
		channel = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (channel >= 0 && connect(channel, (struct sockaddr *)&address, sizeof(address))) fail();
	}
	result = exchange(&w, NULL);
	if (!result) result = wrap(w.object, 0, 0, out);
	pthread_mutex_unlock(&lock);
	return result;
}

/* C++ ABI export: TimedRetryForwarder_new(size_t, size_t, Object, Object*).
 * Ownership of the input reference transfers to the output on success.
 * Returned remote objects inherit the same bounded retry policy.
 */
int32_t _Z23TimedRetryForwarder_newmm6ObjectPS_(size_t timeout, size_t interval,
					   Object object, Object *out)
{
	if (object.invoke != invoke || !object.context || timeout > 60000 || interval > 60000)
		return INVALID;
	pthread_mutex_lock(&lock);
	struct remote *r = object.context;
	r->timeout = timeout;
	r->interval = interval ? interval : 1;
	*out = object;
	pthread_mutex_unlock(&lock);
	return 0;
}
