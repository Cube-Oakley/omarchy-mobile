// SPDX-License-Identifier: GPL-2.0-only
/* Read-only inventory. fastrpc-layout.h is extracted from the exact loaded
 * signal-driver-v1 source by build-snapshots.sh, never guessed offsets.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/completion.h>
#include <linux/idr.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include "fastrpc-layout.h"

static int sample_get(char *buffer, const struct kernel_param *kp)
{
	struct device *dev, *parent;
	struct fastrpc_channel_ctx *channel;
	struct fastrpc_invoke_ctx *ctx;
	struct fastrpc_user *user;
	unsigned long flags;
	int id, length = 0, users = 0, contexts = 0;
	struct { int pid, client, refs, user_refs; u32 sc; bool done, interrupted; } rows[64];
	int nrows = 0, i;

	dev = bus_find_device_by_name(&platform_bus_type, NULL,
		"32300000.remoteproc:glink-edge:fastrpc:compute-cb@2");
	if (!dev)
		return -ENODEV;
	parent = dev->parent;
	if (!parent || !parent->driver ||
	    strcmp(parent->driver->name, APS_SNAPSHOT_DRIVER)) {
		put_device(dev);
		return -EINVAL;
	}
	channel = dev_get_drvdata(parent);
	if (!channel) { put_device(dev); return -ENODEV; }
	spin_lock_irqsave(&channel->lock, flags);
	list_for_each_entry(user, &channel->users, user)
		++users;
	idr_for_each_entry(&channel->ctx_idr, ctx, id) {
		++contexts;
		if (nrows == ARRAY_SIZE(rows))
			continue;
		rows[nrows].pid = ctx->pid;
		rows[nrows].client = ctx->client_id;
		rows[nrows].refs = refcount_read(&ctx->refcount.refcount);
		rows[nrows].user_refs = refcount_read(&ctx->fl->refcount.refcount);
		rows[nrows].sc = ctx->sc;
		rows[nrows].done = ctx->is_work_done;
		rows[nrows++].interrupted = ctx->interrupted;
	}
	spin_unlock_irqrestore(&channel->lock, flags);
	put_device(dev);
	length += scnprintf(buffer, PAGE_SIZE, "open_users=%d contexts=%d shown=%d\n", users, contexts, nrows);
	for (i = 0; i < nrows; ++i)
		length += scnprintf(buffer + length, PAGE_SIZE - length,
			"pid=%d client=%d refs=%d user_refs=%d sc=%x done=%u interrupted=%u\n",
			rows[i].pid, rows[i].client, rows[i].refs, rows[i].user_refs,
			rows[i].sc, rows[i].done, rows[i].interrupted);
	return length;
}
static const struct kernel_param_ops sample_ops = { .get = sample_get };
module_param_cb(sample, &sample_ops, NULL, 0400);
static int __init snapshot_init(void) { return 0; }
static void __exit snapshot_exit(void) { }
module_init(snapshot_init);
module_exit(snapshot_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read-only signal-driver-v1 FastRPC context inventory");
