/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Mainline probe: what Qualcomm's EVA driver (msm-eva, written for the 6.6
 * GKI) expects of the kernel beyond camera.ko's compat header, which is
 * force-included first.
 */
#ifndef _EVA_MAINLINE_COMPAT_H
#define _EVA_MAINLINE_COMPAT_H
#include <linux/dma-buf.h>
#include <linux/fdtable.h>
#include <linux/slab.h>
#include <linux/string.h>

/* strlcpy is gone; its users here ignore the return value. */
#define strlcpy(dst, src, size)		((void)strscpy(dst, src, size))

/* The RCU fd lookup lost its _rcu name (callers hold rcu_read_lock). */
#define files_lookup_fd_rcu(files, fd)	files_lookup_fd_raw(files, fd)

/* Android's heap buffers are plain dma-bufs. */
#define dma_heap_buffer_free(buf)	dma_buf_put(buf)

/* Android's partial CPU access: the whole buffer here. */
#define dma_buf_begin_cpu_access_partial(buf, dir, offset, len) \
	dma_buf_begin_cpu_access(buf, dir)
#define dma_buf_end_cpu_access_partial(buf, dir, offset, len) \
	dma_buf_end_cpu_access(buf, dir)

/*
 * No buffer is lent to another VM here (no secure camera): every buffer
 * belongs to HLOS (VMID 3) alone, read-write. The caller frees both lists.
 */
static inline int mem_buf_dma_buf_copy_vmperm(struct dma_buf *buf, int **vmids,
					      int **perms, int *count)
{
	*vmids = kmalloc_array(1, sizeof(int), GFP_KERNEL);
	*perms = kmalloc_array(1, sizeof(int), GFP_KERNEL);
	if (!*vmids || !*perms) {
		kfree(*vmids);
		kfree(*perms);
		return -ENOMEM;
	}
	(*vmids)[0] = 3;	/* VMID_HLOS */
	(*perms)[0] = 0x6;	/* PERM_READ | PERM_WRITE */
	*count = 1;
	return 0;
}
#endif
