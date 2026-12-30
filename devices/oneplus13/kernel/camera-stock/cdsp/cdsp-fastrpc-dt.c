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

static unsigned int context;
module_param(context, uint, 0444);
MODULE_PARM_DESC(context, "Single diagnostic bank: 1 root, 2 unsigned user");
static bool test_driver;
module_param(test_driver, bool, 0444);
MODULE_PARM_DESC(test_driver, "Select the separately built CDSP-only test driver while offline");
static bool release_driver;
module_param(release_driver, bool, 0444);
MODULE_PARM_DESC(release_driver, "Select the CDSP-only driver with the interrupted-call and last-close fixes "
		 "(fastrpc-cdsp-release, build-release-fix.sh) while offline");
static struct of_changeset changes;

static int match_remoteproc(struct device *dev, const void *unused)
{
	/* The remoteproc class device owns rproc; the PAS parent owns private data. */
	return dev->type && !strcmp(dev->type->name, "remoteproc");
}

static int __init cdsp_fastrpc_init(void)
{
	struct device_node *cdsp, *rpc, *smmu, *bank;
	struct platform_device *pdev;
	struct device *rdev;
	struct rproc *rproc;
	u32 sid, streams[12], phandle;
	const u32 root[] = { 0x19c1, 0, 0xc21, 0, 0xc01, 0x40 };
	const u32 user[] = { 0x1962, 0, 0xc02, 0x20, 0xc42, 0, 0x19c2, 0 };
	const u32 *expected = context == 1 ? root : user;
	int pairs = context == 1 ? 3 : 4, i, count = 0, selected = 0, ret = -EINVAL;

	if ((context != 1 && context != 2) || (test_driver && release_driver) ||
	    !of_machine_is_compatible("oneplus,cph2655-omarchy-probe"))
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
	if (!rpc || of_device_is_available(rpc) || of_node_check_flag(rpc, OF_POPULATED))
		goto put_rpc;
	smmu = of_find_node_by_path("/soc@0/iommu@15000000");
	phandle = smmu ? smmu->phandle : 0;
	of_node_put(smmu);
	if (!phandle || of_property_present(rpc, "qcom,static-pd-contexts"))
		goto put_rpc;
	/* Validate before creating any changes. Disabled banks remain inaccessible. */
	for_each_child_of_node(rpc, bank) {
		count++;
		if (!of_device_is_compatible(bank, "qcom,fastrpc-compute-cb") ||
		    of_property_read_u32(bank, "reg", &sid)) {
			of_node_put(bank);
			goto put_rpc;
		}
		if (sid != context)
			continue;
		selected++;
		if (of_property_count_u32_elems(bank, "iommus") != pairs * 3 ||
		    of_property_read_u32_array(bank, "iommus", streams, pairs * 3) ||
		    !of_property_present(bank, "dma-coherent")) {
			of_node_put(bank);
			goto put_rpc;
		}
		for (i = 0; i < pairs; i++) {
			if (streams[i * 3] != phandle || streams[i * 3 + 1] != expected[i * 2] ||
			    streams[i * 3 + 2] != expected[i * 2 + 1]) {
				of_node_put(bank);
				goto put_rpc;
			}
		}
	}
	if (count != 11 || selected != 1)
		goto put_rpc;
	of_changeset_init(&changes);
	if (test_driver || release_driver) {
		ret = of_changeset_update_prop_string(&changes, rpc, "compatible",
						     release_driver ? "omarchy,fastrpc-cdsp-release" :
						     "omarchy,fastrpc-cdsp-test");
		if (ret)
			goto destroy;
	}
	for_each_child_of_node(rpc, bank) {
		of_property_read_u32(bank, "reg", &sid);
		ret = of_changeset_update_prop_string(&changes, bank, "status",
						     sid == context ? "okay" : "disabled");
		if (ret) {
			of_node_put(bank);
			goto destroy;
		}
	}
	ret = of_changeset_update_prop_string(&changes, rpc, "status", "okay");
	if (!ret)
		ret = of_changeset_apply(&changes);
	if (ret)
		goto destroy;
	pr_info("cdsp-fastrpc: enabled single diagnostic bank %u; start CDSP to bind\n", context);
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
