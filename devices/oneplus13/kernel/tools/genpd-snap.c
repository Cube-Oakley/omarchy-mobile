// SPDX-License-Identifier: GPL-2.0
/*
 * genpd-snap: bring-up tool. At the last step before the SoC sleeps (a
 * syscore suspend hook: after every device's noirq suspend, interrupts off)
 * prints the power domains under CX, their state and performance level,
 * so a CX left voted through sleep shows in dmesg after the resume.
 *   insmod genpd-snap.ko dev=100000.clock-controller   (a device in CX)
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/syscore_ops.h>

static char *dev_name_param = "100000.clock-controller";
module_param_named(dev, dev_name_param, charp, 0444);

static struct generic_pm_domain *root;

static void show(struct generic_pm_domain *genpd, int depth)
{
	struct gpd_link *link;

	pr_info("genpd-snap: %*s%s %s perf %u devices %u suspended %u\n", depth * 2, "",
		genpd->name, genpd->status == GENPD_STATE_ON ? "ON" : "off",
		genpd->performance_state, genpd->device_count, genpd->suspended_count);
	if (depth > 3)
		return;
	list_for_each_entry(link, &genpd->parent_links, parent_node)
		show(link->child, depth + 1);
}

static int snap_suspend(void *data)
{
	if (root)
		show(root, 0);
	return 0;
}

static const struct syscore_ops snap_ops = { .suspend = snap_suspend };
static struct syscore snap = { .ops = &snap_ops };

static int __init genpd_snap_init(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, dev_name_param);

	if (!dev || !dev->pm_domain) {
		put_device(dev);
		return -ENODEV;
	}
	root = container_of(dev->pm_domain, struct generic_pm_domain, domain);
	put_device(dev);
	pr_info("genpd-snap: watching %s\n", root->name);
	register_syscore(&snap);
	return 0;
}

static void __exit genpd_snap_exit(void)
{
	unregister_syscore(&snap);
}

module_init(genpd_snap_init);
module_exit(genpd_snap_exit);
MODULE_DESCRIPTION("Print the CX power domain tree as the SoC sleeps (bring-up)");
MODULE_LICENSE("GPL");
