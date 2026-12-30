// SPDX-License-Identifier: GPL-2.0-only
/* Diagnostic context selection while CDSP is stopped. Reboot to remove.
 * Only a single stock-matched root (1) or unsigned-user (2) bank is exposed.
 * This is not the production concurrent-session/pool allocation policy.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/remoteproc.h>

static struct of_changeset changes;

static int match_remoteproc(struct device *dev, const void *unused)
{
	/* The remoteproc class device owns rproc; the PAS parent owns private data. */
	return dev->type && !strcmp(dev->type->name, "remoteproc");
}

static int __init cdsp_fastrpc_init(void)
{
	struct device_node *cdsp, *rpc;
	struct platform_device *pdev;
	struct device *rdev;
	struct rproc *rproc;
	int ret = -EINVAL;

	if (!of_machine_is_compatible("oneplus,cph2655-omarchy-probe"))
		return -EPERM;
	cdsp = of_find_node_by_path("/soc@0/remoteproc@32300000");
	pdev = of_find_device_by_node(cdsp);
	of_node_put(cdsp);
	if (!pdev)
		return -ENODEV;
	rdev = device_find_child(&pdev->dev, NULL, match_remoteproc);
	if (!rdev) {
		ret = -ENODEV;
		goto put_device;
	}
	rproc = dev_get_drvdata(rdev);
	if (!rproc || &rproc->dev != rdev || strcmp(rproc->name, "cdsp")) {
		put_device(rdev);
		ret = -ENODEV;
		goto put_device;
	}
	mutex_lock(&rproc->lock);
	if (rproc->state != RPROC_OFFLINE) {
		ret = -EBUSY;
		goto unlock;
	}
	rpc = of_find_node_by_path("/soc@0/remoteproc@32300000/glink-edge/fastrpc");
	if (!rpc || !of_device_is_compatible(rpc, "omarchy,fastrpc-cdsp-signal") ||
	    of_node_check_flag(rpc, OF_POPULATED))
		goto put_rpc;
	of_changeset_init(&changes);
	ret = of_changeset_update_prop_string(&changes, rpc, "compatible",
					     "omarchy,fastrpc-cdsp-release");
	if (!ret)
		ret = of_changeset_apply(&changes);
	if (ret)
		goto destroy;
	pr_info("cdsp-fastrpc: selected diagnostic last-close cleanup driver while offline\n");
	goto put_rpc;
destroy:
	of_changeset_destroy(&changes);
put_rpc:
	of_node_put(rpc);
unlock:
	mutex_unlock(&rproc->lock);
	put_device(rdev);
put_device:
	platform_device_put(pdev);
	return ret;
}

module_init(cdsp_fastrpc_init);
/* No module_exit: applied properties and their changeset remain live. */
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Guarded OnePlus 13 single-bank FastRPC diagnostic");
