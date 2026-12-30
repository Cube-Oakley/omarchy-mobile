// SPDX-License-Identifier: GPL-2.0
/*
 * aoss-msg: bring-up tool. Sends one QMP message to the AOSS (the AOP) at
 * load and another at unload, over the qcom_aoss driver's own channel.
 * mainline's debugfs prevent_aoss_sleep sends "{class: aoss_slp, res:
 * sleep: enable}" (no "val"); the form x1e-sleep's aoss-cxsd-only uses to
 * keep the AOP out of AOSD (XO shutdown) while CXSD and DDR LPM go on is:
 *   insmod aoss-msg.ko msg="{class: aoss_slp, res: sleep, val: disable}" \
 *          exit_msg="{class: aoss_slp, res: sleep, val: enable}"
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/soc/qcom/qcom_aoss.h>

static char *msg = "{class: aoss_slp, res: sleep, val: disable}";
module_param(msg, charp, 0444);
static char *exit_msg = "{class: aoss_slp, res: sleep, val: enable}";
module_param(exit_msg, charp, 0444);
static char *aoss = "c300000.power-management";
module_param(aoss, charp, 0444);

static struct device *dev;

static int send(const char *text)
{
	struct qmp *qmp = dev_get_drvdata(dev);
	int ret;

	if (!qmp)
		return -ENODEV;
	ret = qmp_send(qmp, "%s", text);
	pr_info("aoss-msg: \"%s\": %d\n", text, ret);
	return ret;
}

static int __init aoss_msg_init(void)
{
	int ret;

	dev = bus_find_device_by_name(&platform_bus_type, NULL, aoss);
	if (!dev)
		return -ENODEV;
	ret = send(msg);
	if (ret)
		put_device(dev);
	return ret;
}

static void __exit aoss_msg_exit(void)
{
	if (exit_msg && *exit_msg)
		send(exit_msg);
	put_device(dev);
}

module_init(aoss_msg_init);
module_exit(aoss_msg_exit);
MODULE_DESCRIPTION("Send QMP messages to the AOSS (bring-up)");
MODULE_LICENSE("GPL");
