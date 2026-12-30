// SPDX-License-Identifier: GPL-2.0-only
/* CPH2655 ToF bring-up power control. Off by default, with a 30 s deadline.
 * Stock sequence: L5M I/O, L16B analog, 3 ms, PM8550VE-I GPIO3 enable.
 * Ranging/firmware commands remain explicit userspace diagnostic operations.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>

struct tof_power {
	struct regulator *vio, *vana;
	struct gpio_desc *enable;
	struct mutex lock;
	struct delayed_work timeout;
	bool on;
};

static void tof_off(struct tof_power *tof)
{
	if (!tof->on)
		return;
	gpiod_set_value_cansleep(tof->enable, 0);
	regulator_disable(tof->vana);
	regulator_disable(tof->vio);
	tof->on = false;
}

static void tof_timeout(struct work_struct *work)
{
	struct tof_power *tof = container_of(to_delayed_work(work), struct tof_power, timeout);

	mutex_lock(&tof->lock);
	tof_off(tof);
	mutex_unlock(&tof->lock);
}

static ssize_t enabled_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct tof_power *tof = dev_get_drvdata(dev);
	bool on;

	mutex_lock(&tof->lock);
	on = tof->on;
	mutex_unlock(&tof->lock);
	return sysfs_emit(buf, "%u\n", on);
}

static ssize_t enabled_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct tof_power *tof = dev_get_drvdata(dev);
	bool on;
	int ret = kstrtobool(buf, &on);

	if (ret)
		return ret;
	cancel_delayed_work_sync(&tof->timeout);
	mutex_lock(&tof->lock);
	if (!on) {
		tof_off(tof);
	} else if (!tof->on) {
		ret = regulator_enable(tof->vio);
		if (ret)
			goto out;
		ret = regulator_enable(tof->vana);
		if (ret) {
			regulator_disable(tof->vio);
			goto out;
		}
		usleep_range(3000, 4000);
		gpiod_set_value_cansleep(tof->enable, 1);
		usleep_range(10000, 12000);
		tof->on = true;
	}
	if (tof->on)
		mod_delayed_work(system_wq, &tof->timeout, msecs_to_jiffies(30000));
out:
	mutex_unlock(&tof->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR(enabled, 0600, enabled_show, enabled_store);
static struct attribute *tof_attrs[] = { &dev_attr_enabled.attr, NULL };
ATTRIBUTE_GROUPS(tof);

static void tof_cleanup(void *data)
{
	struct tof_power *tof = data;

	cancel_delayed_work_sync(&tof->timeout);
	mutex_lock(&tof->lock);
	tof_off(tof);
	mutex_unlock(&tof->lock);
}

static int tof_suspend(struct device *dev)
{
	tof_cleanup(dev_get_drvdata(dev));
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(tof_pm_ops, tof_suspend, NULL);

static int tof_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct tof_power *tof;
	int ret;

	tof = devm_kzalloc(dev, sizeof(*tof), GFP_KERNEL);
	if (!tof)
		return -ENOMEM;
	tof->vio = devm_regulator_get(dev, "vio");
	if (IS_ERR(tof->vio))
		return dev_err_probe(dev, PTR_ERR(tof->vio), "I/O supply missing\n");
	tof->vana = devm_regulator_get(dev, "vana");
	if (IS_ERR(tof->vana))
		return dev_err_probe(dev, PTR_ERR(tof->vana), "analog supply missing\n");
	/* Stock requests 3.1 V; permit its next supported 8 mV step (3.104 V). */
	ret = regulator_set_voltage(tof->vana, 3100000, 3104000);
	if (ret)
		return dev_err_probe(dev, ret, "analog voltage unavailable\n");
	tof->enable = devm_gpiod_get(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(tof->enable))
		return dev_err_probe(dev, PTR_ERR(tof->enable), "enable GPIO missing\n");
	mutex_init(&tof->lock);
	INIT_DELAYED_WORK(&tof->timeout, tof_timeout);
	platform_set_drvdata(pdev, tof);
	return devm_add_action_or_reset(dev, tof_cleanup, tof);
}

static const struct of_device_id tof_match[] = {
	{ .compatible = "omarchy,cph2655-tof-power" }, { }
};
MODULE_DEVICE_TABLE(of, tof_match);
static struct platform_driver tof_driver = {
	.probe = tof_probe,
	.driver = {
		.name = "oneplus13-tof-power",
		.of_match_table = tof_match,
		.dev_groups = tof_groups,
		.pm = pm_sleep_ptr(&tof_pm_ops),
	},
};
module_platform_driver(tof_driver);
MODULE_DESCRIPTION("OnePlus 13 bounded ToF diagnostic power control");
MODULE_LICENSE("GPL");
