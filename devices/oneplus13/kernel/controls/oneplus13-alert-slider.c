// SPDX-License-Identifier: GPL-2.0-only
/*
 * OnePlus 13 (CPH2655) alert slider: an AK09970 three-axis hall sensor
 * (I2C hub 9, address 0x10) reads the slider's magnet.
 *
 * Positions follow stock's calibration-free rule (oplus_tri_key.c,
 * threeaxis_reboot_get_position, with the DT's default_position_xtolen
 * 4000/5000): x, negated when y is negative, above up_x is the top position,
 * below -down_x the bottom one, the middle otherwise. Reported as the
 * sound-profile axis like the OnePlus 7 Pro's slider: top Silent, middle
 * Vibrate, bottom Ring.
 *
 * Single measurements from deferrable work every poll_ms: the sensor sleeps
 * between them and an idle CPU is never woken for it; whenever the phone is
 * awake the slider is followed within a poll period. A position must read
 * the same twice before it is reported. Register layout from the vendor
 * driver (oplus_ak09970.c): 0x00 company/device ID, 0x17 status + Z, Y, X
 * (big-endian), 0x21 CNTL2 mode (0 power down, 1 single measurement).
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#define AK_REG_WIA	0x00
#define AK_REG_ST_ZYX	0x17
#define AK_REG_CNTL1	0x20
#define AK_REG_CNTL2	0x21
#define AK_WIA		0x48c1
#define AK_MODE_DOWN	0x00
#define AK_MODE_SINGLE	0x01
#define AK_ST_DRDY	BIT(0)

static unsigned int poll_ms = 200;
module_param(poll_ms, uint, 0644);
MODULE_PARM_DESC(poll_ms, "Slider poll period (deferrable), ms");

struct slider {
	struct i2c_client *client;
	struct input_dev *input;
	struct delayed_work work;
	struct mutex lock;
	s16 x, y, z;
	u32 up_x, down_x;
	int candidate, reported;
};

static int ak_write(struct slider *s, u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(s->client, reg, val);
}

static int ak_read(struct slider *s, u8 reg, u8 *buf, int len)
{
	int ret = i2c_smbus_read_i2c_block_data(s->client, reg, len, buf);

	return ret == len ? 0 : ret < 0 ? ret : -EIO;
}

/* One single measurement; the sensor powers down again by itself. */
static int ak_measure(struct slider *s)
{
	u8 buf[7];
	int ret;

	ret = ak_write(s, AK_REG_CNTL2, AK_MODE_SINGLE);
	if (ret)
		return ret;
	usleep_range(10000, 12000);
	ret = ak_read(s, AK_REG_ST_ZYX, buf, sizeof(buf));
	if (ret)
		return ret;
	if (!(buf[0] & AK_ST_DRDY))
		return -EAGAIN;
	s->z = get_unaligned_be16(buf + 1);
	s->y = get_unaligned_be16(buf + 3);
	s->x = get_unaligned_be16(buf + 5);
	return 0;
}

static int slider_position(struct slider *s)
{
	int x = s->y < 0 ? -s->x : s->x;

	if (x > (int)s->up_x)
		return SND_PROFILE_SILENT;
	if (-x > (int)s->down_x)
		return SND_PROFILE_RING;
	return SND_PROFILE_VIBRATE;
}

static void slider_work(struct work_struct *work)
{
	struct slider *s = container_of(to_delayed_work(work), struct slider, work);
	int pos;

	mutex_lock(&s->lock);
	if (!ak_measure(s)) {
		pos = slider_position(s);
		if (pos == s->candidate && pos != s->reported) {
			s->reported = pos;
			input_report_abs(s->input, ABS_SND_PROFILE, pos);
			input_sync(s->input);
		}
		s->candidate = pos;
	}
	mutex_unlock(&s->lock);
	schedule_delayed_work(&s->work, msecs_to_jiffies(max(poll_ms, 20U)));
}

static ssize_t raw_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct slider *s = dev_get_drvdata(dev);
	int ret;

	mutex_lock(&s->lock);
	ret = ak_measure(s);
	if (!ret)
		ret = sysfs_emit(buf, "%d %d %d\n", s->x, s->y, s->z);
	mutex_unlock(&s->lock);
	return ret;
}
static DEVICE_ATTR_RO(raw);

static ssize_t position_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static const char *const names[] = { "silent", "vibrate", "ring" };
	struct slider *s = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", s->reported >= 0 ? names[s->reported] : "unknown");
}
static DEVICE_ATTR_RO(position);

static struct attribute *slider_attrs[] = {
	&dev_attr_raw.attr, &dev_attr_position.attr, NULL
};
ATTRIBUTE_GROUPS(slider);

static void slider_stop(void *data)
{
	struct slider *s = data;

	cancel_delayed_work_sync(&s->work);
	ak_write(s, AK_REG_CNTL2, AK_MODE_DOWN);
}

static int slider_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct slider *s;
	u8 id[2];
	int ret, tries;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->client = client;
	s->up_x = 4000;
	s->down_x = 5000;
	device_property_read_u32(dev, "omarchy,up-x", &s->up_x);
	device_property_read_u32(dev, "omarchy,down-x", &s->down_x);
	s->candidate = s->reported = -1;
	mutex_init(&s->lock);
	i2c_set_clientdata(client, s);

	ret = devm_regulator_get_enable(dev, "vdd");
	if (ret)
		return dev_err_probe(dev, ret, "supply\n");
	usleep_range(1000, 2000);
	ret = ak_read(s, AK_REG_WIA, id, sizeof(id));
	if (ret)
		return dev_err_probe(dev, ret, "no response\n");
	if (get_unaligned_be16(id) != AK_WIA)
		return dev_err_probe(dev, -ENODEV, "unexpected ID %02x%02x\n", id[0], id[1]);
	/* No interrupt sources (CNTL1 is two bytes), powered down between
	 * measurements. */
	ret = i2c_smbus_write_i2c_block_data(client, AK_REG_CNTL1, 2, (u8 [2]){ 0, 0 });
	if (!ret)
		ret = ak_write(s, AK_REG_CNTL2, AK_MODE_DOWN);
	if (ret)
		return dev_err_probe(dev, ret, "setup\n");

	s->input = devm_input_allocate_device(dev);
	if (!s->input)
		return -ENOMEM;
	s->input->name = "Alert slider";
	s->input->phys = "oneplus13-alert-slider/input0";
	s->input->id.bustype = BUS_I2C;
	input_set_abs_params(s->input, ABS_SND_PROFILE, SND_PROFILE_SILENT, SND_PROFILE_RING, 0, 0);

	/* The starting position, before userspace opens the device. */
	for (tries = 0; tries < 5; tries++) {
		if (!ak_measure(s))
			break;
		msleep(20);
	}
	if (tries < 5) {
		s->reported = s->candidate = slider_position(s);
		input_abs_set_val(s->input, ABS_SND_PROFILE, s->reported);
	}
	ret = input_register_device(s->input);
	if (ret)
		return ret;

	INIT_DEFERRABLE_WORK(&s->work, slider_work);
	ret = devm_add_action_or_reset(dev, slider_stop, s);
	if (ret)
		return ret;
	schedule_delayed_work(&s->work, msecs_to_jiffies(poll_ms));
	dev_info(dev, "AK09970 alert slider, position %d\n", s->reported);
	return 0;
}

static int slider_suspend(struct device *dev)
{
	struct slider *s = dev_get_drvdata(dev);

	cancel_delayed_work_sync(&s->work);
	return 0;
}

static int slider_resume(struct device *dev)
{
	struct slider *s = dev_get_drvdata(dev);

	schedule_delayed_work(&s->work, 0);
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(slider_pm, slider_suspend, slider_resume);

static const struct of_device_id slider_of_match[] = {
	{ .compatible = "omarchy,cph2655-alert-slider" },
	{ }
};
MODULE_DEVICE_TABLE(of, slider_of_match);

/* Also for instantiation by hand (new_device) on a tree without the node. */
static const struct i2c_device_id slider_ids[] = {
	{ "op13-alert-slider" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, slider_ids);

static struct i2c_driver slider_driver = {
	.driver = {
		.name = "oneplus13-alert-slider",
		.of_match_table = slider_of_match,
		.dev_groups = slider_groups,
		.pm = pm_sleep_ptr(&slider_pm),
	},
	.probe = slider_probe,
	.id_table = slider_ids,
};
module_i2c_driver(slider_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 13 alert slider (AK09970 hall sensor)");
