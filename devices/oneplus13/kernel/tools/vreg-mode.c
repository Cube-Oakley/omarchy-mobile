// SPDX-License-Identifier: GPL-2.0
/*
 * vreg-mode: bring-up tool. Overrides the apps RSC's active vote for the
 * mode of RPMh regulators (cmd-db names, e.g. smpf5), the register the
 * mainline rpmh-regulator driver writes once from regulator-initial-mode
 * and never again without allowed modes. Its votes are active-only: they
 * hold through sleep, so a buck left in PWM stays in PWM asleep.
 *   insmod vreg-mode.ko vregs=smpd1,smpd4,smpf5,smpi7 modes=6,6,6,6 \
 *          restore=7,7,7,7
 * PMIC5 SMPS: 3 retention, 4 PFM, 6 auto, 7 PWM; LDO: 3, 4 LPM, 7 HPM.
 * rmmod writes restore (the driver's mode again). A second copy built
 * under another name (vreg-sleep.ko) can hold another set at once.
 * sleep=1: the modes go into the sleep set only (the wake set gets restore),
 * for rails that must keep their full mode awake (an LDO's LPM carries tens
 * of mA at most).
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>

#define MAX_VREG 16
#define VRM_MODE 0x8

static char *vregs = "";
module_param(vregs, charp, 0444);
static uint modes[MAX_VREG];
static int nmodes;
module_param_array(modes, uint, &nmodes, 0444);
static uint restore[MAX_VREG];
static int nrestore;
module_param_array(restore, uint, &nrestore, 0444);
static bool sleep_only;
module_param_named(sleep, sleep_only, bool, 0444);
static char *rsc_child = "16500000.rsc:power-controller";
module_param(rsc_child, charp, 0444);

static struct device *voter;
static u32 addrs[MAX_VREG];
static int naddrs;

static int write_modes(const uint *values)
{
	int i, ret;

	for (i = 0; i < naddrs; i++) {
		struct tcs_cmd cmd = { .addr = addrs[i] + VRM_MODE, .data = values[i] };

		if (sleep_only) {
			/* rpmh flushes an address only while its sleep and wake
			 * values differ: restore in both drops it from the sets */
			struct tcs_cmd wake = { .addr = cmd.addr, .data = restore[i] };

			ret = rpmh_write(voter, RPMH_WAKE_ONLY_STATE, &wake, 1);
			ret = ret ?: rpmh_write(voter, RPMH_SLEEP_STATE, &cmd, 1);
		} else {
			ret = rpmh_write(voter, RPMH_ACTIVE_ONLY_STATE, &cmd, 1);
		}
		if (ret) {
			pr_err("vreg-mode: 0x%x mode %u: %d\n", cmd.addr, cmd.data, ret);
			return ret;
		}
	}
	return 0;
}

static int __init vreg_mode_init(void)
{
	char *list, *name, *p;
	int ret;

	voter = bus_find_device_by_name(&platform_bus_type, NULL, rsc_child);
	if (!voter)
		return -ENODEV;
	list = kstrdup(vregs, GFP_KERNEL);
	if (!list) {
		put_device(voter);
		return -ENOMEM;
	}
	p = list;
	while ((name = strsep(&p, ",")) && *name && naddrs < MAX_VREG) {
		u32 addr = cmd_db_read_addr(name);

		if (!addr || naddrs >= nmodes || naddrs >= nrestore) {
			pr_err("vreg-mode: %s not in cmd-db or without modes\n", name);
			kfree(list);
			put_device(voter);
			return -EINVAL;
		}
		pr_info("vreg-mode: %s at 0x%x: mode %u (restore %u)\n", name, addr,
			modes[naddrs], restore[naddrs]);
		addrs[naddrs++] = addr;
	}
	kfree(list);
	ret = write_modes(modes);
	if (ret) {
		write_modes(restore);
		put_device(voter);
	}
	return ret;
}

static void __exit vreg_mode_exit(void)
{
	write_modes(restore);
	put_device(voter);
	pr_info("vreg-mode: restored\n");
}

module_init(vreg_mode_init);
module_exit(vreg_mode_exit);
MODULE_DESCRIPTION("Override RPMh regulator mode votes (bring-up)");
MODULE_LICENSE("GPL");
