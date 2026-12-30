/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef OP13_MINK_PROTOCOL_H
#define OP13_MINK_PROTOCOL_H
#include <stdint.h>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>

/* Private, local little-endian protocol, never a network service. No secrets
 * are logged. Object IDs are scoped to one connection and released on EOF.
 */
#ifndef MINK_SOCKET
#define MINK_SOCKET "/run/omarchy-qtee/mink.sock"
#endif
#define MINK_MAGIC 0x314b4e4d
#define MINK_MAX_ARGS 60
#define MINK_MAX_BYTES (4U << 20)
#define MINK_ENV 1
#define MINK_INVOKE 2
#define MINK_RELEASE 3
struct mink_wire {
	uint32_t magic, command, object, op, counts;
	int32_t result;
	uint32_t value[MINK_MAX_ARGS]; /* buffer sizes or object IDs */
};
static inline unsigned mink_count(uint32_t counts, unsigned group)
{
	return (counts >> (group * 4)) & 15;
}
static inline int mink_read(int fd, void *data, size_t size)
{
	while (size) {
		ssize_t n = read(fd, data, size);
		if (n <= 0) return -1;
		data = (char *)data + n;
		size -= n;
	}
	return 0;
}
static inline int mink_write(int fd, const void *data, size_t size)
{
	while (size) {
		ssize_t n = send(fd, data, size, MSG_NOSIGNAL);
		if (n <= 0) return -1;
		data = (const char *)data + n;
		size -= n;
	}
	return 0;
}
#endif
