// SPDX-License-Identifier: GPL-2.0-only
/*
 * OnePlus 13 (CPH2655) NFC power: the NXP SN220 controller (I2C 0x28 on QUP1
 * SE0; stock "qcom,sn-nci") is held in hard power-down through its VEN line,
 * TLMM 34, which the bootloader leaves high. There is no NFC stack here yet;
 * as on the Pixel, NFC is an on/off switch for the shell (nfc.py): the
 * parameter nfc_ven (0664) drives VEN, and probe turns it off.
 */
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>

static struct gpio_desc *ven;
static DEFINE_MUTEX(ven_lock);

static int ven_set(const char *val, const struct kernel_param *kp)
{
	bool on;
	int ret = kstrtobool(val, &on);

	if (ret)
		return ret;
	mutex_lock(&ven_lock);
	if (ven)
		gpiod_set_value_cansleep(ven, on);
	else
		ret = -ENODEV;
	mutex_unlock(&ven_lock);
	return ret;
}

static int ven_get(char *buf, const struct kernel_param *kp)
{
	int on;

	mutex_lock(&ven_lock);
	on = ven ? gpiod_get_value_cansleep(ven) : -ENODEV;
	mutex_unlock(&ven_lock);
	return on < 0 ? on : sysfs_emit(buf, "%d\n", on);
}

static const struct kernel_param_ops ven_ops = { .set = ven_set, .get = ven_get };
module_param_cb(nfc_ven, &ven_ops, NULL, 0664);
MODULE_PARM_DESC(nfc_ven, "NFC controller power (VEN): 1 on, 0 hard power-down");

static int nfc_power_probe(struct platform_device *pdev)
{
	struct gpio_desc *gpio = devm_gpiod_get(&pdev->dev, "ven", GPIOD_OUT_LOW);

	if (IS_ERR(gpio))
		return dev_err_probe(&pdev->dev, PTR_ERR(gpio), "VEN line\n");
	mutex_lock(&ven_lock);
	ven = gpio;
	mutex_unlock(&ven_lock);
	dev_info(&pdev->dev, "NFC controller held in power-down\n");
	return 0;
}

static void nfc_power_remove(struct platform_device *pdev)
{
	mutex_lock(&ven_lock);
	ven = NULL;
	mutex_unlock(&ven_lock);
}

static const struct of_device_id nfc_power_of_match[] = {
	{ .compatible = "omarchy,cph2655-nfc-power" },
	{ }
};
MODULE_DEVICE_TABLE(of, nfc_power_of_match);

static struct platform_driver nfc_power_driver = {
	.probe = nfc_power_probe,
	.remove = nfc_power_remove,
	.driver = {
		.name = "oneplus13-nfc",
		.of_match_table = nfc_power_of_match,
	},
};
module_platform_driver(nfc_power_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 13 NFC controller power switch");
