// SPDX-License-Identifier: GPL-2.0
/*
 * icc-hold: bring-up tool. Holds an interconnect vote on a named path of an
 * existing platform device (its DT "interconnects"), independent of that
 * device's driver, until the module is removed.
 *   insmod icc-hold.ko dev=ae00000.display-subsystem path=mdp0-mem peak=4000000
 */
#include <linux/device.h>
#include <linux/interconnect.h>
#include <linux/module.h>
#include <linux/platform_device.h>

static char *dev = "";
module_param(dev, charp, 0444);
static char *path = "";
module_param(path, charp, 0444);
static uint avg;
module_param(avg, uint, 0444);
static uint peak = 4000000;
module_param(peak, uint, 0444);
static uint tag;	/* 0: always; 3: active and wake only; 4: sleep only */
module_param(tag, uint, 0444);

static struct device *holder;
static struct icc_path *held;

static int __init icc_hold_init(void)
{
	int ret;

	holder = bus_find_device_by_name(&platform_bus_type, NULL, dev);
	if (!holder)
		return -ENODEV;
	held = of_icc_get(holder, path);
	if (IS_ERR_OR_NULL(held)) {
		put_device(holder);
		return held ? PTR_ERR(held) : -ENOENT;
	}
	if (tag)
		icc_set_tag(held, tag);
	ret = icc_set_bw(held, avg, peak);
	if (ret) {
		icc_put(held);
		put_device(holder);
		return ret;
	}
	pr_info("icc-hold: %s %s avg=%u peak=%u kBps tag=%u\n", dev, path, avg, peak, tag);
	return 0;
}

static void __exit icc_hold_exit(void)
{
	icc_put(held);
	put_device(holder);
	pr_info("icc-hold: released\n");
}

module_init(icc_hold_init);
module_exit(icc_hold_exit);
MODULE_DESCRIPTION("Hold an interconnect vote (bring-up)");
MODULE_LICENSE("GPL");
