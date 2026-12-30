// SPDX-License-Identifier: GPL-2.0
/*
 * icc-pair: bring-up tool. Holds an interconnect vote between two provider
 * nodes named directly (icc_get), for paths no device tree consumer has:
 * e.g. llcc_mc -> ebi votes only DDR (MC0, ACV), qnm_gpu -> qns_llcc only
 * the system-cache fabric (SH0, SH1). The vote is made for an existing
 * platform device and lasts until the module is removed.
 *   insmod icc-pair.ko dev=1c00000.pcie src=llcc_mc dst=ebi avg=1 peak=1
 */
#include <linux/device.h>
#include <linux/interconnect.h>
#include <linux/module.h>
#include <linux/platform_device.h>

static char *dev = "1c00000.pcie";
module_param(dev, charp, 0444);
static char *src = "";
module_param(src, charp, 0444);
static char *dst = "";
module_param(dst, charp, 0444);
static uint avg = 1;
module_param(avg, uint, 0444);
static uint peak = 1;
module_param(peak, uint, 0444);
static uint tag;	/* 0: always; 3: active and wake only; 4: sleep only */
module_param(tag, uint, 0444);

static struct device *holder;
static struct icc_path *held;

static int __init icc_pair_init(void)
{
	int ret;

	holder = bus_find_device_by_name(&platform_bus_type, NULL, dev);
	if (!holder)
		return -ENODEV;
	held = icc_get(holder, src, dst);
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
	pr_info("icc-pair: %s -> %s avg=%u peak=%u kBps tag=%u\n", src, dst, avg, peak, tag);
	return 0;
}

static void __exit icc_pair_exit(void)
{
	icc_put(held);
	put_device(holder);
	pr_info("icc-pair: released\n");
}

module_init(icc_pair_init);
module_exit(icc_pair_exit);
MODULE_DESCRIPTION("Hold an interconnect vote between named nodes (bring-up)");
MODULE_LICENSE("GPL");
