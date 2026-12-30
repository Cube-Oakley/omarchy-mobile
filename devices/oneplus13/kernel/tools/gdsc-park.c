// SPDX-License-Identifier: GPL-2.0
/*
 * gdsc-park: power off CX power domains nothing uses. pd_ignore_unused (on
 * the built-in command line) leaves a domain the boot turned on and no
 * driver claims on for good: the USB3 PHY's gcc_usb3_phy_gdsc (this phone's
 * USB is USB2 only) stayed ON with no device, which kept CX on, at the
 * nominal level the USB controller voted last, through every suspend
 * (genpd-snap, October 23), so CX could never collapse. Each named child of
 * the CX domain gets a stand-in device that is never in use: its runtime
 * suspend lets genpd power the domain off, as for any idle domain. rmmod
 * powers it on again.
 *   insmod gdsc-park.ko domains=gcc_usb3_phy_gdsc
 * It did not do it: the domain stays on as genpd's stay_on (boot-on domains
 * kept on until the provider's sync_state, which GCC never reaches: some of
 * its consumers never probe). Forcing GCC's sync_state does it:
 *   printf 1 > /sys/bus/platform/devices/100000.clock-controller/state_synced
 * (exactly "1", no newline). Kept for the record.
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>

static char *domains[4] = { "gcc_usb3_phy_gdsc" };
static int ndomains = 1;
module_param_array(domains, charp, &ndomains, 0444);
static char *cx_dev = "100000.clock-controller";
module_param(cx_dev, charp, 0444);

static struct device *parked[4];
static int nparked;

static struct generic_pm_domain *child(struct generic_pm_domain *parent, const char *name)
{
	struct gpd_link *link;

	list_for_each_entry(link, &parent->parent_links, parent_node)
		if (link->child->name && !strcmp(link->child->name, name))
			return link->child;
	return NULL;
}

static int __init gdsc_park_init(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, cx_dev);
	struct generic_pm_domain *cx;
	int i, ret;

	if (!dev || !dev->pm_domain) {
		put_device(dev);
		return -ENODEV;
	}
	cx = container_of(dev->pm_domain, struct generic_pm_domain, domain);
	put_device(dev);
	for (i = 0; i < ndomains; i++) {
		struct generic_pm_domain *pd = child(cx, domains[i]);
		struct device *stand_in;

		if (!pd) {
			pr_err("gdsc-park: %s is not under %s\n", domains[i], cx->name);
			continue;
		}
		if (pd->device_count) {
			pr_err("gdsc-park: %s has devices: not parked\n", pd->name);
			continue;
		}
		stand_in = root_device_register(domains[i]);
		if (IS_ERR(stand_in))
			continue;
		ret = pm_genpd_add_device(pd, stand_in);
		if (ret) {
			root_device_unregister(stand_in);
			continue;
		}
		pm_runtime_enable(stand_in);
		pm_runtime_get_sync(stand_in);
		pm_runtime_put_sync(stand_in);
		parked[nparked++] = stand_in;
		pr_info("gdsc-park: %s %s\n", pd->name, pd->status == GENPD_STATE_ON ? "still ON" : "off");
	}
	return nparked ? 0 : -ENODEV;
}

static void __exit gdsc_park_exit(void)
{
	int i;

	for (i = 0; i < nparked; i++) {
		pm_runtime_get_sync(parked[i]);	/* on again, as the boot left it */
		pm_runtime_disable(parked[i]);
		pm_genpd_remove_device(parked[i]);
		root_device_unregister(parked[i]);
	}
}

module_init(gdsc_park_init);
module_exit(gdsc_park_exit);
MODULE_DESCRIPTION("Power off unused CX power domains (bring-up)");
MODULE_LICENSE("GPL");
