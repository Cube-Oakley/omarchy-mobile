/* SPDX-License-Identifier: GPL-2.0-only */
/* Mainline probe shim: no lending buffers to other VMs (secure camera off). */
#ifndef _COMPAT_MEM_BUF_H
#define _COMPAT_MEM_BUF_H
#include <linux/errno.h>
struct dma_buf;
struct mem_buf_lend_kernel_arg {
	unsigned int nr_acl_entries;
	int *vmids;
	int *perms;
	u64 memparcel_hdl;
};
static inline int mem_buf_lend(struct dma_buf *buf, struct mem_buf_lend_kernel_arg *arg)
{
	return -EOPNOTSUPP;
}
#endif
