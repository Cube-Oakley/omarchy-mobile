// SPDX-License-Identifier: GPL-2.0
/*
 * pci-d3-root: bring-up tool. The SM8750 root port advertises Hot-Plug, so
 * without native pciehp the PCI core never puts it in D3 and pcie-qcom keeps
 * the link and controller up through system suspend. This clears the port's
 * hot-plug flags and allows D3 at runtime, as kernel/power/experimental/0001
 * does at enumeration, without a new boot image. Not reverted on unload.
 *   insmod pci-d3-root.ko [domain= bus= devfn=] [allow=0|1]
 * allow (writable, default 1) is the port's D3 permission (bridge_d3), read
 * by the PCI core at every system suspend: the suspend adapter allows D3
 * only while the Wi-Fi chip is parked (October 23: a powered chip behind a
 * root port in D3 resets the SoC out of DDR sleep).
 */
#include <linux/module.h>
#include <linux/pci.h>

static unsigned int domain, bus, devfn;
module_param(domain, uint, 0444);
module_param(bus, uint, 0444);
module_param(devfn, uint, 0444);

static struct pci_dev *port;
static bool allow = true;

static int allow_set(const char *val, const struct kernel_param *kp)
{
	int ret = param_set_bool(val, kp);

	if (!ret && port)
		port->bridge_d3 = allow;
	return ret;
}

static const struct kernel_param_ops allow_ops = {
	.set = allow_set,
	.get = param_get_bool,
};
module_param_cb(allow, &allow_ops, &allow, 0644);
MODULE_PARM_DESC(allow, "D3 allowed for the root port (bridge_d3), default 1");

static int __init pci_d3_root_init(void)
{
	port = pci_get_domain_bus_and_slot(domain, bus, devfn);
	if (!port)
		return -ENODEV;
	if (pci_pcie_type(port) != PCI_EXP_TYPE_ROOT_PORT) {
		pci_dev_put(port);
		port = NULL;
		return -EINVAL;
	}
	pr_info("pci-d3-root: %s hotplug=%u pciehp=%u bridge_d3=%u -> 0 0 %u\n",
		pci_name(port), port->is_hotplug_bridge, port->is_pciehp, port->bridge_d3, allow);
	port->is_hotplug_bridge = 0;
	port->is_pciehp = 0;
	port->bridge_d3 = allow;
	return 0;
}

static void __exit pci_d3_root_exit(void)
{
	pci_dev_put(port);
}

module_init(pci_d3_root_init);
module_exit(pci_d3_root_exit);
MODULE_DESCRIPTION("Allow D3 on a soldered-down root port (bring-up)");
MODULE_LICENSE("GPL");
