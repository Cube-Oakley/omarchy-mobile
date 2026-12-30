// SPDX-License-Identifier: GPL-2.0-only
/* One-shot recovery of the exact signal-driver-v1's completed orphan calls.
 * No code patching, driver replacement, unmapping live buffers or firmware
 * changes. Uses the context's own registered put_work callback. Build with
 * the hash-checked layout from build-snapshots.sh. Run only with all CDSP
 * clients closed. A production fix belongs in last-close, patch 0006.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/completion.h>
#include <linux/idr.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include "fastrpc-layout.h"

static bool apply;
module_param(apply, bool, 0400);
static unsigned int expected;
module_param(expected, uint, 0400);

static int __init reap_init(void)
{
	struct device *dev, *parent;
	struct fastrpc_channel_ctx *channel;
	struct fastrpc_invoke_ctx *ctx, *contexts[64];
	unsigned long flags;
	int id, n = 0, i, ret = 0;

	if (!expected || expected > ARRAY_SIZE(contexts))
		return -EINVAL;
	dev = bus_find_device_by_name(&platform_bus_type, NULL,
		"32300000.remoteproc:glink-edge:fastrpc:compute-cb@2");
	if (!dev)
		return -ENODEV;
	parent = dev->parent;
	if (!parent || !parent->driver ||
	    strcmp(parent->driver->name, "omarchy,fastrpc-cdsp-signal")) {
		ret = -EINVAL;
		goto done;
	}
	channel = dev_get_drvdata(parent);
	if (!channel) { ret = -ENODEV; goto done; }
	spin_lock_irqsave(&channel->lock, flags);
	if (!list_empty(&channel->users)) { ret = -EBUSY; goto unlock; }
	idr_for_each_entry(&channel->ctx_idr, ctx, id) {
		if (n == ARRAY_SIZE(contexts) || !ctx->is_work_done ||
		    !ctx->interrupted || refcount_read(&ctx->refcount.refcount) != 1 ||
		    !ctx->put_work.func) {
			ret = -EBUSY;
			goto unlock;
		}
		contexts[n++] = ctx;
	}
	if (n != expected) { ret = -ESTALE; goto unlock; }
	if (apply)
		for (i = 0; i < n; ++i)
			kref_get(&contexts[i]->refcount);
unlock:
	spin_unlock_irqrestore(&channel->lock, flags);
	if (ret)
		goto done;
	if (!apply) {
		pr_info("aps-fastrpc-reap: dry run verified %d completed orphan calls\n", n);
		goto done;
	}
	/* Finish any callback epilogue before calling its release function. */
	for (i = 0; i < n; ++i) {
		flush_work(&contexts[i]->put_work);
		if (refcount_read(&contexts[i]->refcount.refcount) != 2)
			ret = -EBUSY;
	}
	if (ret) {
		for (i = 0; i < n; ++i)
			contexts[i]->put_work.func(&contexts[i]->put_work);
		goto done;
	}
	for (i = 0; i < n; ++i) {
		struct fastrpc_user *user = contexts[i]->fl;
		work_func_t put = contexts[i]->put_work.func;
		spin_lock(&user->lock);
		list_del_init(&contexts[i]->node);
		spin_unlock(&user->lock);
		put(&contexts[i]->put_work); /* abandoned caller reference */
		put(&contexts[i]->put_work); /* diagnostic pin; may free ctx */
	}
	pr_info("aps-fastrpc-reap: released %d completed orphan calls\n", n);
done:
	put_device(dev);
	return ret;
}
static void __exit reap_exit(void) { }
module_init(reap_init);
module_exit(reap_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Guarded recovery of completed signal-driver-v1 orphan calls");
