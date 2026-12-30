// SPDX-License-Identifier: GPL-2.0
/*
 * arc-floor: bring-up tool. Votes a minimum ARC level (an hlvl index into the
 * resource's cmd-db table) for RPMh ARC resources in the apps RSC's sleep set,
 * as stock's rpmh-regulators do with their minimum of RETENTION. Nothing in
 * mainline votes mx.lvl or ebi.lvl, so their sleep vote is hlvl 0 (off).
 * The wake (and active) vote stays 0: only for resources nothing else votes.
 *   insmod arc-floor.ko res=mx.lvl,ebi.lvl hlvl=1
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>

static char *res = "mx.lvl,ebi.lvl";
module_param(res, charp, 0444);
static uint hlvl = 1;
module_param(hlvl, uint, 0444);
/* resources another driver votes (cx.lvl): sleep value only, its wake kept */
static char *sleep_only = "";
module_param(sleep_only, charp, 0444);
static char *rsc_child = "16500000.rsc:power-controller";
module_param(rsc_child, charp, 0444);

static struct device *voter;
static u32 addrs[8];
static bool keep_wake[8];
static int naddrs;

static int vote(u32 level)
{
	int i, ret = 0;

	for (i = 0; i < naddrs && !ret; i++) {
		struct tcs_cmd cmd = { .addr = addrs[i], .data = level };
		struct tcs_cmd wake = { .addr = addrs[i], .data = 0 };

		/* rpmh flushes a request only with both values set and different */
		ret = keep_wake[i] ? 0 : rpmh_write(voter, RPMH_WAKE_ONLY_STATE, &wake, 1);
		ret = ret ?: rpmh_write(voter, RPMH_SLEEP_STATE, &cmd, 1);
	}
	return ret;
}

static int __init arc_floor_init(void)
{
	char *list, *name, *p;
	int ret;

	voter = bus_find_device_by_name(&platform_bus_type, NULL, rsc_child);
	if (!voter)
		return -ENODEV;
	list = kstrdup(res, GFP_KERNEL);
	if (!list) {
		put_device(voter);
		return -ENOMEM;
	}
	p = list;
	while ((name = strsep(&p, ",")) && naddrs < ARRAY_SIZE(addrs)) {
		u32 addr = cmd_db_read_addr(name);

		if (!addr) {
			pr_err("arc-floor: %s not in cmd-db\n", name);
			kfree(list);
			put_device(voter);
			return -ENOENT;
		}
		keep_wake[naddrs] = strstr(sleep_only, name) != NULL;
		pr_info("arc-floor: %s at 0x%x: sleep hlvl %u%s\n", name, addr, hlvl,
			keep_wake[naddrs] ? " (wake kept)" : "");
		addrs[naddrs++] = addr;
	}
	kfree(list);
	ret = vote(hlvl);
	if (ret)
		put_device(voter);
	return ret;
}

static void __exit arc_floor_exit(void)
{
	vote(0);
	put_device(voter);
	pr_info("arc-floor: released\n");
}

module_init(arc_floor_init);
module_exit(arc_floor_exit);
MODULE_DESCRIPTION("Hold ARC sleep-set floors (bring-up)");
MODULE_LICENSE("GPL");
