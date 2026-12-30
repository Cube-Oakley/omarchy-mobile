// SPDX-License-Identifier: GPL-2.0-only
/*
 * OnePlus 13 (CPH2655) camera bring-up: power one camera sensor and read
 * its chip ID, before there is a sensor driver or CAMSS.
 *
 * The DT node (a child of the sensor's I2C or CCI bus) names the sensor's
 * supplies (vio, vana, vdig, optional vaf and two board extras), its MCLK,
 * an optional power domain, its reset line, the ID register and value, and
 * optionally a page-select write before the ID read (omarchy,id-page:
 * register, value; the S5KJN5 needs 0xfcfc = 0x4000). Probe powers the
 * sensor in stock's order (vio, vana, vdig, MCLK, reset released), reads the
 * 16-bit ID, and powers it down again. sysfs: sensor_power (0/1) holds the sensor
 * powered for experiments over i2c-dev; id reads the ID again.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>

struct cam {
	struct i2c_client *client;
	struct regulator_bulk_data supplies[6];
	int num_supplies;
	struct clk *mclk;
	struct gpio_desc *reset;
	struct mutex lock;
	u32 id_reg, id, page[2];
	bool has_page;
	const char *label;
	bool powered;
};

static const char *const supply_names[] = {
	"vio", "vana", "vdig", "vaf", "vcustom1", "vcustom2",
};

static int cam_power_on(struct cam *c)
{
	struct device *dev = &c->client->dev;
	int ret, i;

	if (c->powered)
		return 0;
	ret = pm_runtime_resume_and_get(dev);
	if (ret)
		return ret;
	gpiod_set_value_cansleep(c->reset, 1);
	for (i = 0; i < c->num_supplies; i++) {
		ret = regulator_enable(c->supplies[i].consumer);
		if (ret)
			goto err_supplies;
		usleep_range(1000, 1500);
	}
	ret = clk_prepare_enable(c->mclk);
	if (ret)
		goto err_supplies;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(c->reset, 0);
	usleep_range(10000, 12000);
	c->powered = true;
	return 0;

err_supplies:
	while (--i >= 0)
		regulator_disable(c->supplies[i].consumer);
	pm_runtime_put(dev);
	return ret;
}

static void cam_power_off(struct cam *c)
{
	int i;

	if (!c->powered)
		return;
	gpiod_set_value_cansleep(c->reset, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(c->mclk);
	for (i = c->num_supplies - 1; i >= 0; i--)
		regulator_disable(c->supplies[i].consumer);
	pm_runtime_put(&c->client->dev);
	c->powered = false;
}

/* 16-bit register address, 16-bit big-endian value. */
static int cam_read16(struct cam *c, u16 reg, u16 *val)
{
	u8 addr[2], data[2];
	struct i2c_msg msgs[] = {
		{ .addr = c->client->addr, .len = 2, .buf = addr },
		{ .addr = c->client->addr, .flags = I2C_M_RD, .len = 2, .buf = data },
	};
	int ret;

	put_unaligned_be16(reg, addr);
	ret = i2c_transfer(c->client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret != ARRAY_SIZE(msgs))
		return ret < 0 ? ret : -EIO;
	*val = get_unaligned_be16(data);
	return 0;
}

static int cam_write16(struct cam *c, u16 reg, u16 val)
{
	u8 buf[4];
	struct i2c_msg msg = { .addr = c->client->addr, .len = 4, .buf = buf };
	int ret;

	put_unaligned_be16(reg, buf);
	put_unaligned_be16(val, buf + 2);
	ret = i2c_transfer(c->client->adapter, &msg, 1);
	return ret == 1 ? 0 : ret < 0 ? ret : -EIO;
}

/* With the sensor powered (or powering it for the read). */
static int cam_read_id(struct cam *c, u16 *id)
{
	bool was = c->powered;
	int ret = cam_power_on(c);

	if (ret)
		return ret;
	if (c->has_page)
		ret = cam_write16(c, c->page[0], c->page[1]);
	if (!ret)
		ret = cam_read16(c, c->id_reg, id);
	if (!was)
		cam_power_off(c);
	return ret;
}

static ssize_t id_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct cam *c = dev_get_drvdata(dev);
	u16 id;
	int ret;

	mutex_lock(&c->lock);
	ret = cam_read_id(c, &id);
	mutex_unlock(&c->lock);
	return ret ? ret : sysfs_emit(buf, "0x%04x\n", id);
}
static DEVICE_ATTR_RO(id);

static ssize_t sensor_power_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct cam *c = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", c->powered);
}

static ssize_t sensor_power_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct cam *c = dev_get_drvdata(dev);
	bool on;
	int ret = kstrtobool(buf, &on);

	if (ret)
		return ret;
	mutex_lock(&c->lock);
	if (on)
		ret = cam_power_on(c);
	else
		cam_power_off(c);
	mutex_unlock(&c->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(sensor_power);

static struct attribute *cam_attrs[] = { &dev_attr_id.attr, &dev_attr_sensor_power.attr, NULL };
ATTRIBUTE_GROUPS(cam);

static void cam_remove(struct i2c_client *client)
{
	struct cam *c = i2c_get_clientdata(client);

	mutex_lock(&c->lock);
	cam_power_off(c);
	mutex_unlock(&c->lock);
	pm_runtime_disable(&client->dev);
}

static int cam_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct cam *c;
	u16 id;
	int ret, i;

	c = devm_kzalloc(dev, sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->client = client;
	mutex_init(&c->lock);
	i2c_set_clientdata(client, c);
	c->label = "camera";
	of_property_read_string(dev->of_node, "label", &c->label);
	ret = of_property_read_u32(dev->of_node, "omarchy,id-reg", &c->id_reg);
	if (!ret)
		ret = of_property_read_u32(dev->of_node, "omarchy,id", &c->id);
	if (ret)
		return dev_err_probe(dev, ret, "ID register and value\n");
	c->has_page = !of_property_read_u32_array(dev->of_node, "omarchy,id-page", c->page, 2);

	for (i = 0; i < ARRAY_SIZE(supply_names); i++) {
		struct regulator *r = devm_regulator_get_optional(dev, supply_names[i]);

		if (IS_ERR(r)) {
			if (PTR_ERR(r) == -ENODEV)
				continue;
			return dev_err_probe(dev, PTR_ERR(r), "%s supply\n", supply_names[i]);
		}
		c->supplies[c->num_supplies].supply = supply_names[i];
		c->supplies[c->num_supplies++].consumer = r;
	}
	c->mclk = devm_clk_get(dev, NULL);
	if (IS_ERR(c->mclk))
		return dev_err_probe(dev, PTR_ERR(c->mclk), "MCLK\n");
	c->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(c->reset))
		return dev_err_probe(dev, PTR_ERR(c->reset), "reset line\n");

	pm_runtime_enable(dev);
	mutex_lock(&c->lock);
	ret = cam_read_id(c, &id);
	mutex_unlock(&c->lock);
	if (ret)
		dev_warn(dev, "%s camera: no ID read (%d), MCLK %lu Hz\n",
			 c->label, ret, clk_get_rate(c->mclk));
	else
		dev_info(dev, "%s camera: ID 0x%04x at 0x%04x (expected 0x%04x)%s\n",
			 c->label, id, c->id_reg, c->id, id == c->id ? "" : ": mismatch");
	return 0;
}

static const struct of_device_id cam_of_match[] = {
	{ .compatible = "omarchy,cph2655-camera-probe" },
	{ }
};
MODULE_DEVICE_TABLE(of, cam_of_match);

static struct i2c_driver cam_driver = {
	.driver = {
		.name = "oneplus13-camera-probe",
		.of_match_table = cam_of_match,
		.dev_groups = cam_groups,
	},
	.probe = cam_probe,
	.remove = cam_remove,
};
module_i2c_driver(cam_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 13 camera sensor power and ID probe");
