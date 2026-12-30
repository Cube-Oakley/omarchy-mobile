// SPDX-License-Identifier: GPL-2.0
/*
 * gdsc-off: bring-up tool. gcc-sm8750 marks the PCIe GDSCs PWRSTS_RET_ON,
 * so genpd's power-off leaves them on through suspend and the PCIe
 * controller stays powered, which (armada-os, SM8750) hangs the wake unless
 * a PCIe bus vote stays in the sleep set, and that vote blocks CX shutdown.
 * This sets the GDSCs of the named devices to PWRSTS_OFF_ON until rmmod,
 * so they collapse when their devices suspend. pcie-qcom re-initialises the
 * controller on resume only after it took the link to L2 (pci->suspended).
 *   insmod gdsc-off.ko devs=1c00000.pcie,1c06000.phy
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include "gdsc.h"

static char *devs[4] = { "1c00000.pcie", "1c06000.phy" };
static int ndevs = 2;
module_param_array(devs, charp, &ndevs, 0444);

static struct gdsc *changed[4];
static u8 old[4];
static int nchanged;

static int __init gdsc_off_init(void)
{
	int i;

	for (i = 0; i < ndevs; i++) {
		struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, devs[i]);
		struct generic_pm_domain *genpd;
		struct gdsc *sc;

		if (!dev || !dev->pm_domain) {
			pr_err("gdsc-off: %s: no device or no power domain\n", devs[i]);
			put_device(dev);
			continue;
		}
		genpd = container_of(dev->pm_domain, struct generic_pm_domain, domain);
		sc = container_of(genpd, struct gdsc, pd);
		put_device(dev);
		if (!genpd->name || strncmp(genpd->name, "gcc_pcie", 8)) {
			pr_err("gdsc-off: %s: domain %s is not a PCIe GDSC\n", devs[i], genpd->name);
			continue;
		}
		old[nchanged] = sc->pwrsts;
		*(u8 *)&sc->pwrsts = PWRSTS_OFF_ON;	/* const in struct gdsc; the struct is writable data */
		changed[nchanged++] = sc;
		pr_info("gdsc-off: %s: %s pwrsts 0x%x -> 0x%x\n", devs[i], genpd->name,
			old[nchanged - 1], sc->pwrsts);
	}
	return nchanged ? 0 : -ENODEV;
}

static void __exit gdsc_off_exit(void)
{
	int i;

	for (i = 0; i < nchanged; i++)
		*(u8 *)&changed[i]->pwrsts = old[i];
	pr_info("gdsc-off: restored\n");
}

module_init(gdsc_off_init);
module_exit(gdsc_off_exit);
MODULE_DESCRIPTION("Let PCIe GDSCs collapse in suspend (bring-up)");
MODULE_LICENSE("GPL");
