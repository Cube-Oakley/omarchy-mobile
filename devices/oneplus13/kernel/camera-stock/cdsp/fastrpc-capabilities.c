// SPDX-License-Identifier: MIT
/* Read actual DSP capabilities through the upstream kernel ABI. No PD creation. */
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "fastrpc.h"

int main(void)
{
	int fd = open("/dev/fastrpc-cdsp-secure", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		perror("open CDSP");
		return 1;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	for (unsigned int id = 1; id <= 9; id++) {
		struct fastrpc_ioctl_capability cap = { .attribute_id = id };
		if (ioctl(fd, FASTRPC_IOCTL_GET_DSP_INFO, &cap)) {
			perror("GET_DSP_INFO");
			close(fd);
			return 1;
		}
		printf("CDSP attribute %u = %u (0x%x)\n", id, cap.capability, cap.capability);
	}
	if (close(fd)) {
		perror("close CDSP");
		return 1;
	}
	puts("CDSP capability transport PASS; no inference tested");
	return 0;
}
