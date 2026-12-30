// SPDX-License-Identifier: GPL-2.0
/*
 * rsc-vote: bring-up tool. Puts raw RPMh commands for cmd-db resources that
 * no Linux driver votes into the apps RSC's sleep and wake sets, the way
 * stock's fast-path DCVS votes MC4 and SH5 (sleep 0 with the valid bit, wake
 * y=1). The values are the TCS data words; rmmod returns both sets to 0.
 *   insmod rsc-vote.ko res=MC4,SH5 sleep=0x60000000,0x60000000 \
 *          wake=0x60000001,0x60000001
 * Never name a resource a driver already votes (MC0, SH0, ACV, CN0, ...):
 * the RSC cache holds one value per address, and the driver would overwrite
 * it, or this module would overwrite the driver's.
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <soc/qcom/cmd-db.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>

#define MAX_RES 8

static char *res = "MC4,SH5";
module_param(res, charp, 0444);
static uint sleep_val[MAX_RES] = { 0x60000000, 0x60000000 };
static int nsleep = 2;
module_param_array_named(sleep, sleep_val, uint, &nsleep, 0444);
static uint wake_val[MAX_RES] = { 0x60000001, 0x60000001 };
static int nwake = 2;
module_param_array_named(wake, wake_val, uint, &nwake, 0444);
static char *rsc_child = "16500000.rsc:power-controller";
module_param(rsc_child, charp, 0444);

static struct device *voter;
static u32 addrs[MAX_RES];
static int naddrs;

static int vote(bool release)
{
	int i, ret = 0;

	for (i = 0; i < naddrs && !ret; i++) {
		struct tcs_cmd wake = { .addr = addrs[i],
					.data = release ? 0 : wake_val[i] };
		struct tcs_cmd sleep = { .addr = addrs[i],
					 .data = release ? 0 : sleep_val[i] };

		/* rpmh flushes a request only with both values set and different */
		ret = rpmh_write(voter, RPMH_WAKE_ONLY_STATE, &wake, 1);
		ret = ret ?: rpmh_write(voter, RPMH_SLEEP_STATE, &sleep, 1);
	}
	return ret;
}

static int __init rsc_vote_init(void)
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
	while ((name = strsep(&p, ",")) && naddrs < MAX_RES) {
		u32 addr = cmd_db_read_addr(name);

		if (!addr || naddrs >= nsleep || naddrs >= nwake) {
			pr_err("rsc-vote: %s not in cmd-db or without values\n", name);
			kfree(list);
			put_device(voter);
			return -EINVAL;
		}
		pr_info("rsc-vote: %s at 0x%x: sleep 0x%08x wake 0x%08x\n", name,
			addr, sleep_val[naddrs], wake_val[naddrs]);
		addrs[naddrs++] = addr;
	}
	kfree(list);
	ret = vote(false);
	if (ret)
		put_device(voter);
	return ret;
}

static void __exit rsc_vote_exit(void)
{
	vote(true);
	put_device(voter);
	pr_info("rsc-vote: released\n");
}

module_init(rsc_vote_init);
module_exit(rsc_vote_exit);
MODULE_DESCRIPTION("Raw apps RSC sleep/wake votes (bring-up)");
MODULE_LICENSE("GPL");
