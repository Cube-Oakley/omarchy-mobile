// SPDX-License-Identifier: GPL-2.0-only
/*
 * CPH2655 magnetic accessory sensor: MXM1120 on I2C hub 9, address 0x0f.
 * Register definitions and power rails verified against the OnePlus release.
 * Expose raw signed Hall measurements through IIO. Do not infer lid/lock state
 * or apply calibration until the owner's actual magnetic accessory is tested.
 * Measurements are on demand; both supplies are released between reads.
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/iio/iio.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regulator/consumer.h>

#define MXM_INTSRS 0x01
#define MXM_SRST 0x07
#define MXM_OPF 0x08
#define MXM_DID 0x09
#define MXM_ST1 0x10
#define MXM_ID 0x9c
#define MXM_80HZ 0x40
#define MXM_ON 0x01

struct op13_cover {
	struct i2c_client *client;
	struct regulator_bulk_data supplies[2];
	struct mutex lock;
};

static int cover_power_on(struct op13_cover *cover)
{
	int ret = regulator_bulk_enable(ARRAY_SIZE(cover->supplies), cover->supplies);

	if (!ret)
		usleep_range(10000, 12000);
	return ret;
}

static int cover_measure(struct op13_cover *cover, int *value)
{
	struct i2c_client *client = cover->client;
	u8 data[3];
	int ret, off_ret, n;

	ret = cover_power_on(cover);
	if (ret)
		return ret;
	ret = i2c_smbus_write_byte_data(client, MXM_SRST, 1);
	if (ret)
		goto out;
	usleep_range(10000, 12000);
	/* Stock sensitivity selection 1, 10-bit resolution; interrupts off. */
	ret = i2c_smbus_write_byte_data(client, MXM_INTSRS, 1);
	if (ret)
		goto out;
	ret = i2c_smbus_write_byte_data(client, MXM_OPF, MXM_80HZ | MXM_ON);
	if (ret)
		goto out;
	for (n = 0; n < 5; n++) {
		usleep_range(13000, 15000);
		ret = i2c_smbus_read_i2c_block_data(client, MXM_ST1, sizeof(data), data);
		if (ret != sizeof(data)) {
			ret = ret < 0 ? ret : -EIO;
			goto out;
		}
		if (data[0] & BIT(0)) {
			*value = data[1] | ((data[2] & BIT(6)) << 2);
			if (data[2] & BIT(7))
				*value -= 512;
			ret = 0;
			goto out;
		}
	}
	ret = -ETIMEDOUT;
out:
	off_ret = i2c_smbus_write_byte_data(client, MXM_OPF, MXM_80HZ);
	if (!ret)
		ret = off_ret;
	off_ret = regulator_bulk_disable(ARRAY_SIZE(cover->supplies), cover->supplies);
	return ret ? ret : off_ret;
}

static int cover_read_raw(struct iio_dev *indio_dev,
			  const struct iio_chan_spec *chan,
			  int *val, int *val2, long mask)
{
	struct op13_cover *cover = iio_priv(indio_dev);
	int ret;

	if (mask != IIO_CHAN_INFO_RAW)
		return -EINVAL;
	mutex_lock(&cover->lock);
	ret = cover_measure(cover, val);
	mutex_unlock(&cover->lock);
	return ret ? ret : IIO_VAL_INT;
}

static const struct iio_info cover_info = {
	.read_raw = cover_read_raw,
};

static const struct iio_chan_spec cover_channels[] = {
	{
		.type = IIO_MAGN,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW),
	},
};

static int cover_probe(struct i2c_client *client)
{
	struct iio_dev *indio_dev;
	struct op13_cover *cover;
	int ret, off_ret;

	if (!i2c_check_functionality(client->adapter,
			I2C_FUNC_SMBUS_BYTE_DATA | I2C_FUNC_SMBUS_READ_I2C_BLOCK))
		return -EOPNOTSUPP;
	indio_dev = devm_iio_device_alloc(&client->dev, sizeof(*cover));
	if (!indio_dev)
		return -ENOMEM;
	cover = iio_priv(indio_dev);
	cover->client = client;
	mutex_init(&cover->lock);
	cover->supplies[0].supply = "vddio";
	cover->supplies[1].supply = "vdd";
	ret = devm_regulator_bulk_get(&client->dev, ARRAY_SIZE(cover->supplies), cover->supplies);
	if (ret)
		return dev_err_probe(&client->dev, ret, "supplies unavailable\n");
	ret = cover_power_on(cover);
	if (ret)
		return dev_err_probe(&client->dev, ret, "power-on failed\n");
	ret = i2c_smbus_read_byte_data(client, MXM_DID);
	off_ret = regulator_bulk_disable(ARRAY_SIZE(cover->supplies), cover->supplies);
	if (ret < 0)
		return dev_err_probe(&client->dev, ret, "identity read failed\n");
	if (ret != MXM_ID)
		return dev_err_probe(&client->dev, -ENODEV, "unexpected device ID %#x\n", ret);
	if (off_ret)
		return off_ret;
	indio_dev->name = "oneplus13-magnetic-cover";
	indio_dev->info = &cover_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = cover_channels;
	indio_dev->num_channels = ARRAY_SIZE(cover_channels);
	return devm_iio_device_register(&client->dev, indio_dev);
}

static const struct of_device_id cover_of_match[] = {
	{ .compatible = "omarchy,cph2655-magnetic-cover" },
	{ }
};
MODULE_DEVICE_TABLE(of, cover_of_match);

static struct i2c_driver cover_driver = {
	.driver = {
		.name = "oneplus13-magnetic-cover",
		.of_match_table = cover_of_match,
	},
	.probe = cover_probe,
};
module_i2c_driver(cover_driver);
MODULE_DESCRIPTION("OnePlus 13 MXM1120 magnetic accessory sensor");
MODULE_LICENSE("GPL");
