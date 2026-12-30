// SPDX-License-Identifier: GPL-2.0-only
/*
 * Enable one disabled device-tree node at runtime (OnePlus 13 bring-up).
 *
 * Sets status = "okay" through an OF changeset; the platform bus notifier
 * then creates and probes the device. Lets a risky consumer (first: the
 * modem remoteproc) probe after boot, under observation, instead of during
 * early hardware start. Only allowlisted nodes; the change is never reverted
 * (reboot to undo). Init always returns -EAGAIN, so nothing stays loaded.
 */
#include <linux/module.h>
#include <linux/of.h>

static char *node = "/soc@0/remoteproc@4080000";
module_param(node, charp, 0444);
MODULE_PARM_DESC(node, "Full path of the node to enable");

static const char *const allowed[] = {
	"/soc@0/remoteproc@4080000",	/* MPSS */
	"/soc@0/ipa@3f40000",		/* modem data path */
	"/soc@0/geniqup@9c0000/i2c@9a4000",	/* I2C hub 9: alert slider hall sensor */
	"/soc@0/geniqup@ac0000/spi@a94000",	/* SPI 5: IR LED */
};

static int __init op13_of_enable_init(void)
{
	struct of_changeset cs;
	struct device_node *np;
	const char *status;
	int i, ret;

	if (!of_machine_is_compatible("oneplus,cph2655-omarchy-probe"))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(allowed); i++)
		if (!strcmp(node, allowed[i]))
			break;
	if (i == ARRAY_SIZE(allowed))
		return -EPERM;
	np = of_find_node_by_path(node);
	if (!np)
		return -ENODEV;
	ret = -EBUSY;
	if (of_property_read_string(np, "status", &status) || strcmp(status, "disabled"))
		goto put;
	of_changeset_init(&cs);
	ret = of_changeset_update_prop_string(&cs, np, "status", "okay");
	if (!ret)
		ret = of_changeset_apply(&cs);
	if (ret) {
		of_changeset_destroy(&cs);
		goto put;
	}
	pr_info("op13-of-enable: %pOF enabled\n", np);
	/* The applied changeset owns the new property; keep it for good. */
	ret = -EAGAIN;
put:
	of_node_put(np);
	return ret;
}
module_init(op13_of_enable_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 13: enable one allowlisted DT node at runtime");
