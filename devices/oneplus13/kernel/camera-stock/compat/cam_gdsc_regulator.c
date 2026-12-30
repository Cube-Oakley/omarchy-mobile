// SPDX-License-Identifier: GPL-2.0-only
/*
 * Mainline probe: stock's camera driver takes the camera GDSCs as regulators
 * ("camss-vdd-supply = <&cam_cc_titan_top_gdsc>"); mainline has them as the
 * camera clock controller's power domains. One regulator per node of
 * compatible "omarchy,cam-gdsc-regulator" (dt/stockcam-glue.dtsi), backed by
 * the node's power domain: enabled, it holds the domain on. Its modes are
 * the GDSC's control, as stock's GDSC regulators have them: FAST hands the
 * domain to the hardware (the ICP and EVA firmware power IPE, OFE and EVA's
 * core themselves), NORMAL takes it back.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>

struct cam_gdsc {
	struct device *dev;
	struct regulator_desc desc;
	unsigned int mode;
	bool on;
};

static int cam_gdsc_enable(struct regulator_dev *rdev)
{
	struct cam_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret;

	ret = pm_runtime_resume_and_get(gdsc->dev);
	if (!ret)
		gdsc->on = true;
	return ret;
}

static int cam_gdsc_disable(struct regulator_dev *rdev)
{
	struct cam_gdsc *gdsc = rdev_get_drvdata(rdev);

	gdsc->on = false;
	return pm_runtime_put_sync(gdsc->dev) < 0 ? -EIO : 0;
}

static int cam_gdsc_is_enabled(struct regulator_dev *rdev)
{
	struct cam_gdsc *gdsc = rdev_get_drvdata(rdev);

	return gdsc->on;
}

static int cam_gdsc_set_mode(struct regulator_dev *rdev, unsigned int mode)
{
	struct cam_gdsc *gdsc = rdev_get_drvdata(rdev);
	int ret;

	if (mode != REGULATOR_MODE_FAST && mode != REGULATOR_MODE_NORMAL)
		return -EINVAL;
	ret = dev_pm_genpd_set_hwmode(gdsc->dev, mode == REGULATOR_MODE_FAST);
	if (!ret)
		gdsc->mode = mode;
	return ret;
}

static unsigned int cam_gdsc_get_mode(struct regulator_dev *rdev)
{
	struct cam_gdsc *gdsc = rdev_get_drvdata(rdev);

	return gdsc->mode;
}

static const struct regulator_ops cam_gdsc_ops = {
	.enable = cam_gdsc_enable,
	.disable = cam_gdsc_disable,
	.is_enabled = cam_gdsc_is_enabled,
	.set_mode = cam_gdsc_set_mode,
	.get_mode = cam_gdsc_get_mode,
};

static int cam_gdsc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config config = { };
	struct regulator_init_data *init_data;
	struct regulator_dev *rdev;
	struct cam_gdsc *gdsc;
	int ret;

	gdsc = devm_kzalloc(dev, sizeof(*gdsc), GFP_KERNEL);
	if (!gdsc)
		return -ENOMEM;
	gdsc->dev = dev;
	gdsc->mode = REGULATOR_MODE_NORMAL;
	gdsc->desc.name = dev_name(dev);
	gdsc->desc.ops = &cam_gdsc_ops;
	gdsc->desc.type = REGULATOR_VOLTAGE;
	/* No owner: the consumers are in this module too (a module reference
	 * would pin it), and camera_exit unbinds them before this driver. */

	/* The platform bus attached the node's power domain; it stays off
	 * until the regulator is enabled. */
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	config.dev = dev;
	config.of_node = dev->of_node;
	config.driver_data = gdsc;
	init_data = of_get_regulator_init_data(dev, dev->of_node, &gdsc->desc);
	if (!init_data)
		return -ENOMEM;
	init_data->constraints.valid_ops_mask |= REGULATOR_CHANGE_STATUS | REGULATOR_CHANGE_MODE;
	init_data->constraints.valid_modes_mask |= REGULATOR_MODE_NORMAL | REGULATOR_MODE_FAST;
	config.init_data = init_data;

	rdev = devm_regulator_register(dev, &gdsc->desc, &config);
	return PTR_ERR_OR_ZERO(rdev);
}

static const struct of_device_id cam_gdsc_of_match[] = {
	{ .compatible = "omarchy,cam-gdsc-regulator" },
	{ }
};

struct platform_driver cam_gdsc_regulator_driver = {
	.probe = cam_gdsc_probe,
	.driver = {
		.name = "cam-gdsc-regulator",
		.of_match_table = cam_gdsc_of_match,
	},
};
