// SPDX-License-Identifier: GPL-2.0-only
/*
 * OnePlus 13 (CPH2655) under-display fingerprint sensor (Goodix G3S,
 * ultrasonic): the board side stock's fingerprint HAL drives through
 * /dev/fingerprint_dev. The sensor's SPI bus belongs to TrustZone; only the
 * trusted app (uff_gx, in QTEE) talks to it. Linux powers it (TLMM 83
 * enables its supply), resets it (TLMM 78) and reports its interrupt
 * (TLMM 99, rising).
 *
 * The interface is stock's (OPLUS "UFF" driver, uff/driver/fp_driver.c in
 * OnePlus's SM8750 kernel modules, GPL-2.0): ioctls on magic 'O', and
 * events read() as struct fingerprint_message_t (sensor interrupt, touch
 * down/up over the sensor, fingerprint UI shown/hidden, stop waiting).
 * Netlink delivery is refused, so the HAL reads events instead.
 *
 * Stock's touch firmware reports a finger on the sensor area; here the
 * shell does, through the platform device's "touch" attribute ("1 X Y" for
 * down, "0" for up), and "ui_ready" ("1" shown, "0" hidden) stands in for
 * the panel's fingerprint UI notifications. Events queue (newest kept) so
 * a touch up is never lost behind an interrupt.
 */
#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/kfifo.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/power_supply.h>
#include <linux/proc_fs.h>
#include <linux/thermal.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define FP_IOC_MAGIC			'O'
#define FP_IOC_INIT			_IOR(FP_IOC_MAGIC, 0, uint8_t)
#define FP_IOC_EXIT			_IO(FP_IOC_MAGIC, 1)
#define FP_IOC_RESET			_IO(FP_IOC_MAGIC, 2)
#define FP_IOC_ENABLE_IRQ		_IO(FP_IOC_MAGIC, 3)
#define FP_IOC_DISABLE_IRQ		_IO(FP_IOC_MAGIC, 4)
#define FP_IOC_ENABLE_SPI_CLK		_IOW(FP_IOC_MAGIC, 5, uint32_t)
#define FP_IOC_DISABLE_SPI_CLK		_IO(FP_IOC_MAGIC, 6)
#define FP_IOC_ENABLE_POWER		_IO(FP_IOC_MAGIC, 7)
#define FP_IOC_DISABLE_POWER		_IO(FP_IOC_MAGIC, 8)
#define FP_IOC_INPUT_KEY_EVENT		_IOW(FP_IOC_MAGIC, 9, struct fp_key)
#define FP_IOC_ENTER_SLEEP_MODE		_IO(FP_IOC_MAGIC, 10)
#define FP_IOC_GET_FW_INFO		_IOR(FP_IOC_MAGIC, 11, uint8_t)
#define FP_IOC_REMOVE			_IO(FP_IOC_MAGIC, 12)
#define FP_IOC_RD_IRQ_VALUE		_IOW(FP_IOC_MAGIC, 13, int32_t)
#define FP_IOC_POWER_RESET		_IO(FP_IOC_MAGIC, 17)
#define FP_IOC_WAKELOCK_TIMEOUT_ENABLE	_IO(FP_IOC_MAGIC, 18)
#define FP_IOC_WAKELOCK_TIMEOUT_DISABLE	_IO(FP_IOC_MAGIC, 19)
#define FP_IOC_CLEAN_TOUCH_FLAG		_IO(FP_IOC_MAGIC, 20)
#define FP_IOC_AUTO_SEND_TOUCHDOWN	_IO(FP_IOC_MAGIC, 21)
#define FP_IOC_AUTO_SEND_TOUCHUP	_IO(FP_IOC_MAGIC, 22)
#define FP_IOC_STOP_WAIT_INTERRUPT_EVENT _IO(FP_IOC_MAGIC, 23)
#define FP_IOC_RESET_GPIO_CTL_LOW	_IO(FP_IOC_MAGIC, 25)
#define FP_IOC_RESET_GPIO_CTL_HIGH	_IO(FP_IOC_MAGIC, 26)
#define FP_IOC_IRQ_GPIO_CTL_HIGH	_IO(FP_IOC_MAGIC, 27)
#define FP_IOC_IRQ_GPIO_CTL_LOW		_IO(FP_IOC_MAGIC, 28)
#define FP_IOC_NETLINK_INIT		_IO(FP_IOC_MAGIC, 29)
#define FP_IOC_RD_NETLINK_VALUE		_IO(FP_IOC_MAGIC, 30)
#define FP_IOC_LHBM_TEMPERATURE		_IO(FP_IOC_MAGIC, 31)
#define FP_IOC_BATT_TEMPERATURE		_IO(FP_IOC_MAGIC, 32)
#define FP_IOC_FRAME_TEMPERATURE	_IO(FP_IOC_MAGIC, 33)
#define FP_IOC_INTR3_ENABLE		_IO(FP_IOC_MAGIC, 34)
#define FP_IOC_INTR3_DISABLE		_IO(FP_IOC_MAGIC, 35)

#define FP_DRIVER_INTERRUPT		2
#define FP_IRQ_WAKE_MS			500
#define FP_CMD_WAKE_MS			1000
#define FP_INVALID_TEMP			(-100)
#define FP_SHELL_ABNORMAL_TEMP		1000

/* Message modules and events (stock fingerprint_event.h) */
enum { E_FP_TP = 0, E_FP_LCD = 1, E_FP_HAL = 2, E_FP_SENSOR = 3 };
enum {
	E_FP_EVENT_IRQ = 1,
	E_FP_EVENT_TP_TOUCHDOWN = 4,
	E_FP_EVENT_TP_TOUCHUP = 5,
	E_FP_EVENT_UI_READY = 6,
	E_FP_EVENT_UI_DISAPPEAR = 7,
	E_FP_EVENT_STOP_INTERRUPT = 8,
};

#define FP_MAX_MESSAGE_SIZE		128

struct fingerprint_message_t {
	int module;
	int event;
	int in_size;
	char in_buf[FP_MAX_MESSAGE_SIZE];
	int out_size;
	char out_buf[FP_MAX_MESSAGE_SIZE];
};

/* Touch over the sensor area, as stock's touch driver reports it */
struct fp_underscreen_info {
	u8 touch_state;
	u8 area_rate;
	u16 x;
	u16 y;
	int touch_early_down_flag;
	long is_touch_fp_area_cnt;
	ktime_t touch_fp_area_time;
	ktime_t fp_down_time;
	int tp_firmware_time;
};

struct fp_key {
	u32 key;
	u32 value;
};

struct fp_dev {
	struct device *dev;
	struct gpio_desc *reset;
	struct gpio_desc *power;
	struct gpio_desc *irq_gpio;
	int irq;
	bool irq_enabled;
	bool irq_requested;
	bool irq_wake;
	bool powered;
	unsigned int users;
	unsigned int last_touch;
	struct mutex lock;		/* users, power, irq */
	spinlock_t msg_lock;		/* msgs */
	DECLARE_KFIFO(msgs, struct fingerprint_message_t, 8);
	wait_queue_head_t wait;
	struct wakeup_source *irq_ws;
	struct wakeup_source *cmd_ws;
	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct proc_dir_entry *proc;
};

static struct fp_dev *fp_global;

static void fp_send(struct fp_dev *fp, int module, int event,
		    const void *data, unsigned int size)
{
	struct fingerprint_message_t msg = { .module = module, .event = event };
	unsigned long flags;

	if (data && size) {
		msg.out_size = min_t(unsigned int, size, FP_MAX_MESSAGE_SIZE);
		memcpy(msg.out_buf, data, msg.out_size);
	}
	spin_lock_irqsave(&fp->msg_lock, flags);
	if (kfifo_is_full(&fp->msgs))
		kfifo_skip(&fp->msgs);
	kfifo_put(&fp->msgs, msg);
	spin_unlock_irqrestore(&fp->msg_lock, flags);
	wake_up_interruptible(&fp->wait);
}

static void fp_touch(struct fp_dev *fp, unsigned int state, u16 x, u16 y)
{
	struct fp_underscreen_info info = {
		.touch_state = state,
		.x = x,
		.y = y,
		.fp_down_time = ktime_get(),
	};

	/* Stock forwards only changes of state. */
	if (state == fp->last_touch)
		return;
	fp->last_touch = state;
	__pm_wakeup_event(fp->irq_ws, FP_IRQ_WAKE_MS);
	fp_send(fp, E_FP_TP, state ? E_FP_EVENT_TP_TOUCHDOWN : E_FP_EVENT_TP_TOUCHUP,
		&info, sizeof(info));
}

static irqreturn_t fp_irq_thread(int irq, void *data)
{
	struct fp_dev *fp = data;

	__pm_wakeup_event(fp->irq_ws, FP_IRQ_WAKE_MS);
	fp_send(fp, E_FP_SENSOR, E_FP_EVENT_IRQ, NULL, 0);
	return IRQ_HANDLED;
}

static void fp_power(struct fp_dev *fp, bool on)
{
	if (fp->powered == on)
		return;
	gpiod_set_value_cansleep(fp->power, on);
	fp->powered = on;
	/* Stock waits 30 ms after either switch. */
	msleep(30);
}

static void fp_hw_reset(struct fp_dev *fp, unsigned int delay_ms)
{
	gpiod_set_value_cansleep(fp->reset, 0);
	mdelay(5);
	gpiod_set_value_cansleep(fp->reset, 1);
	mdelay(delay_ms);
}

static void fp_enable_irq(struct fp_dev *fp, bool enable)
{
	if (!fp->irq_requested || fp->irq_enabled == enable)
		return;
	if (enable)
		enable_irq(fp->irq);
	else
		disable_irq(fp->irq);
	fp->irq_enabled = enable;
}

static int fp_thermal_zone_temp(const char *name)
{
	struct thermal_zone_device *tz = thermal_zone_get_zone_by_name(name);
	int temp;

	if (IS_ERR(tz) || thermal_zone_get_temp(tz, &temp))
		return INT_MIN;
	return temp / 1000;
}

/* Stock's: the coolest shell sensor, for the local HBM's compensation */
static int fp_lhbm_temperature(void)
{
	static const char * const zones[] = { "shell_front", "shell_frame", "shell_back" };
	int i, t, min = 65;

	for (i = 0; i < ARRAY_SIZE(zones); i++) {
		t = fp_thermal_zone_temp(zones[i]);
		if (t == INT_MIN)
			return FP_SHELL_ABNORMAL_TEMP;
		min = min(min, t);
	}
	return min;
}

static int fp_battery_temperature(void)
{
	union power_supply_propval val;
	struct power_supply *psy = power_supply_get_by_name("battery");
	int temp = FP_INVALID_TEMP;

	if (!psy)
		return temp;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_TEMP, &val))
		temp = val.intval / 10;
	power_supply_put(psy);
	return temp;
}

static long fp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct fp_dev *fp = file->private_data;
	void __user *uarg = (void __user *)arg;
	int ret = 0, t;

	if (_IOC_TYPE(cmd) != FP_IOC_MAGIC)
		return -ENODEV;

	mutex_lock(&fp->lock);
	switch (cmd) {
	case FP_IOC_INIT:
	case FP_IOC_EXIT:
	case FP_IOC_ENABLE_SPI_CLK:
	case FP_IOC_DISABLE_SPI_CLK:
	case FP_IOC_ENTER_SLEEP_MODE:
	case FP_IOC_GET_FW_INFO:
	case FP_IOC_INPUT_KEY_EVENT:
	case FP_IOC_INTR3_ENABLE:
	case FP_IOC_INTR3_DISABLE:
	case FP_IOC_IRQ_GPIO_CTL_HIGH:	/* an input: stock's write does nothing */
	case FP_IOC_IRQ_GPIO_CTL_LOW:
		break;
	case FP_IOC_RESET:
		fp_hw_reset(fp, 10);
		break;
	case FP_IOC_ENABLE_IRQ:
		fp_enable_irq(fp, true);
		break;
	case FP_IOC_DISABLE_IRQ:
		fp_enable_irq(fp, false);
		break;
	case FP_IOC_ENABLE_POWER:
		fp_power(fp, true);
		break;
	case FP_IOC_DISABLE_POWER:
		fp_power(fp, false);
		break;
	case FP_IOC_POWER_RESET:
		fp_power(fp, false);
		fp_power(fp, true);
		break;
	case FP_IOC_REMOVE:
	case FP_IOC_STOP_WAIT_INTERRUPT_EVENT:
		fp_send(fp, E_FP_HAL, E_FP_EVENT_STOP_INTERRUPT, NULL, 0);
		break;
	case FP_IOC_RD_IRQ_VALUE:
		ret = put_user(gpiod_get_value_cansleep(fp->irq_gpio), (int32_t __user *)uarg);
		break;
	case FP_IOC_WAKELOCK_TIMEOUT_ENABLE:
		__pm_wakeup_event(fp->cmd_ws, FP_CMD_WAKE_MS);
		break;
	case FP_IOC_WAKELOCK_TIMEOUT_DISABLE:
		__pm_relax(fp->cmd_ws);
		break;
	case FP_IOC_CLEAN_TOUCH_FLAG:
		fp->last_touch = 0;
		break;
	case FP_IOC_AUTO_SEND_TOUCHDOWN:
		fp_touch(fp, 1, 0, 0);
		break;
	case FP_IOC_AUTO_SEND_TOUCHUP:
		fp_touch(fp, 0, 0, 0);
		break;
	case FP_IOC_RESET_GPIO_CTL_LOW:
		gpiod_set_value_cansleep(fp->reset, 0);
		break;
	case FP_IOC_RESET_GPIO_CTL_HIGH:
		gpiod_set_value_cansleep(fp->reset, 1);
		break;
	case FP_IOC_NETLINK_INIT:	/* no netlink: events go through read() */
		break;
	case FP_IOC_RD_NETLINK_VALUE:
		ret = put_user(FP_DRIVER_INTERRUPT, (int32_t __user *)uarg);
		break;
	case FP_IOC_LHBM_TEMPERATURE:
		ret = put_user(fp_lhbm_temperature(), (int32_t __user *)uarg);
		break;
	case FP_IOC_BATT_TEMPERATURE:
		ret = put_user(fp_battery_temperature(), (int32_t __user *)uarg);
		break;
	case FP_IOC_FRAME_TEMPERATURE:
		t = fp_thermal_zone_temp("shell_frame");
		ret = put_user(t == INT_MIN ? FP_INVALID_TEMP : t, (int32_t __user *)uarg);
		break;
	default:
		dev_dbg(fp->dev, "unsupported ioctl %#x\n", cmd);
		break;
	}
	mutex_unlock(&fp->lock);
	return ret;
}

static ssize_t fp_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	struct fp_dev *fp = file->private_data;
	struct fingerprint_message_t msg;
	unsigned long flags;
	int ret, got;

	if (count != sizeof(msg))
		return 0;
	for (;;) {
		spin_lock_irqsave(&fp->msg_lock, flags);
		got = kfifo_get(&fp->msgs, &msg);
		spin_unlock_irqrestore(&fp->msg_lock, flags);
		if (got)
			break;
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(fp->wait, !kfifo_is_empty(&fp->msgs));
		if (ret)
			return ret;
	}
	if (copy_to_user(buf, &msg, sizeof(msg)))
		return -EFAULT;
	return sizeof(msg);
}

/*
 * With nobody touching it, the sensor raises its interrupt about once a
 * minute while the HAL runs (the HAL then exchanges a few commands with it).
 * Letting that wake the phone from suspend cost a wake a minute, so it is
 * opt-in, as screen-off fingerprint is on the Pixel; read at the HAL's open.
 * Awake, the interrupt works either way, and one that arrives in suspend is
 * replayed on resume.
 */
static bool wake_on_irq;
module_param(wake_on_irq, bool, 0644);
MODULE_PARM_DESC(wake_on_irq, "Let the sensor's interrupt wake the phone from suspend");

static int fp_open(struct inode *inode, struct file *file)
{
	struct fp_dev *fp = container_of(inode->i_cdev, struct fp_dev, cdev);
	unsigned long flags;
	int ret = 0;

	mutex_lock(&fp->lock);
	if (!fp->users) {
		spin_lock_irqsave(&fp->msg_lock, flags);
		kfifo_reset(&fp->msgs);
		spin_unlock_irqrestore(&fp->msg_lock, flags);
		fp->last_touch = 0;
		ret = request_threaded_irq(fp->irq, NULL, fp_irq_thread,
					   IRQF_TRIGGER_RISING | IRQF_ONESHOT,
					   "oneplus13-fp", fp);
		if (ret)
			goto out;
		fp->irq_wake = wake_on_irq && !enable_irq_wake(fp->irq);
		fp->irq_requested = true;
		fp->irq_enabled = true;
	}
	fp->users++;
	file->private_data = fp;
	nonseekable_open(inode, file);
out:
	mutex_unlock(&fp->lock);
	return ret;
}

static int fp_release(struct inode *inode, struct file *file)
{
	struct fp_dev *fp = file->private_data;

	mutex_lock(&fp->lock);
	if (!--fp->users) {
		/* Last close: hold the sensor in reset and switch it off. */
		gpiod_set_value_cansleep(fp->reset, 0);
		mdelay(3);
		fp_power(fp, false);
		if (fp->irq_wake)
			disable_irq_wake(fp->irq);
		fp->irq_wake = false;
		free_irq(fp->irq, fp);
		fp->irq_requested = false;
		fp->irq_enabled = false;
	}
	mutex_unlock(&fp->lock);
	return 0;
}

static const struct file_operations fp_fops = {
	.owner		= THIS_MODULE,
	.open		= fp_open,
	.release	= fp_release,
	.read		= fp_read,
	.unlocked_ioctl	= fp_ioctl,
	.compat_ioctl	= compat_ptr_ioctl,
};

/* /proc/fp_kernel_event: how events reach the HAL (stock reads it) */
static ssize_t fp_event_type_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	int type = FP_DRIVER_INTERRUPT;

	if (count != sizeof(type))
		return -EINVAL;
	if (copy_to_user(buf, &type, sizeof(type)))
		return -EFAULT;
	return sizeof(type);
}

static const struct proc_ops fp_event_type_ops = {
	.proc_read = fp_event_type_read,
};

static ssize_t touch_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct fp_dev *fp = dev_get_drvdata(dev);
	unsigned int state, x = 0, y = 0;

	if (sscanf(buf, "%u %u %u", &state, &x, &y) < 1 || state > 1)
		return -EINVAL;
	mutex_lock(&fp->lock);
	fp_touch(fp, state, x, y);
	mutex_unlock(&fp->lock);
	return count;
}
static DEVICE_ATTR_WO(touch);

static ssize_t ui_ready_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct fp_dev *fp = dev_get_drvdata(dev);
	bool ready;

	if (kstrtobool(buf, &ready))
		return -EINVAL;
	fp_send(fp, E_FP_LCD, ready ? E_FP_EVENT_UI_READY : E_FP_EVENT_UI_DISAPPEAR, NULL, 0);
	return count;
}
static DEVICE_ATTR_WO(ui_ready);

static ssize_t powered_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct fp_dev *fp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", fp->powered);
}
static DEVICE_ATTR_RO(powered);

static struct attribute *fp_attrs[] = {
	&dev_attr_touch.attr,
	&dev_attr_ui_ready.attr,
	&dev_attr_powered.attr,
	NULL
};
ATTRIBUTE_GROUPS(fp);

static int fp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device *cdev_dev;
	struct fp_dev *fp;
	int ret;

	if (fp_global)
		return -EBUSY;
	fp = devm_kzalloc(dev, sizeof(*fp), GFP_KERNEL);
	if (!fp)
		return -ENOMEM;
	fp->dev = dev;
	mutex_init(&fp->lock);
	spin_lock_init(&fp->msg_lock);
	INIT_KFIFO(fp->msgs);
	init_waitqueue_head(&fp->wait);

	/* Held in reset and unpowered until the HAL asks. */
	fp->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(fp->reset))
		return dev_err_probe(dev, PTR_ERR(fp->reset), "reset gpio\n");
	fp->power = devm_gpiod_get(dev, "power", GPIOD_OUT_LOW);
	if (IS_ERR(fp->power))
		return dev_err_probe(dev, PTR_ERR(fp->power), "power gpio\n");
	fp->irq_gpio = devm_gpiod_get(dev, "irq", GPIOD_IN);
	if (IS_ERR(fp->irq_gpio))
		return dev_err_probe(dev, PTR_ERR(fp->irq_gpio), "irq gpio\n");
	fp->irq = gpiod_to_irq(fp->irq_gpio);
	if (fp->irq < 0)
		return dev_err_probe(dev, fp->irq, "irq\n");

	fp->irq_ws = wakeup_source_register(dev, "fingerprint-irq");
	fp->cmd_ws = wakeup_source_register(dev, "fingerprint-cmd");
	if (!fp->irq_ws || !fp->cmd_ws) {
		ret = -ENOMEM;
		goto err_ws;
	}
	device_init_wakeup(dev, true);

	ret = alloc_chrdev_region(&fp->devt, 0, 1, "fingerprint_dev");
	if (ret)
		goto err_ws;
	cdev_init(&fp->cdev, &fp_fops);
	fp->cdev.owner = THIS_MODULE;
	ret = cdev_add(&fp->cdev, fp->devt, 1);
	if (ret)
		goto err_region;
	fp->class = class_create("oplus_fp");
	if (IS_ERR(fp->class)) {
		ret = PTR_ERR(fp->class);
		goto err_cdev;
	}
	cdev_dev = device_create(fp->class, dev, fp->devt, fp, "fingerprint_dev");
	if (IS_ERR(cdev_dev)) {
		ret = PTR_ERR(cdev_dev);
		goto err_class;
	}
	fp->proc = proc_create("fp_kernel_event", 0444, NULL, &fp_event_type_ops);

	platform_set_drvdata(pdev, fp);
	fp_global = fp;
	dev_info(dev, "fingerprint board ready (irq %d)\n", fp->irq);
	return 0;

err_class:
	class_destroy(fp->class);
err_cdev:
	cdev_del(&fp->cdev);
err_region:
	unregister_chrdev_region(fp->devt, 1);
err_ws:
	wakeup_source_unregister(fp->cmd_ws);
	wakeup_source_unregister(fp->irq_ws);
	return ret;
}

static void fp_remove(struct platform_device *pdev)
{
	struct fp_dev *fp = platform_get_drvdata(pdev);

	proc_remove(fp->proc);
	device_destroy(fp->class, fp->devt);
	class_destroy(fp->class);
	cdev_del(&fp->cdev);
	unregister_chrdev_region(fp->devt, 1);
	gpiod_set_value_cansleep(fp->reset, 0);
	gpiod_set_value_cansleep(fp->power, 0);
	wakeup_source_unregister(fp->cmd_ws);
	wakeup_source_unregister(fp->irq_ws);
	fp_global = NULL;
}

static const struct of_device_id fp_of_match[] = {
	{ .compatible = "oplus,fp_spi" },
	{ }
};
MODULE_DEVICE_TABLE(of, fp_of_match);

static struct platform_driver fp_driver = {
	.probe = fp_probe,
	.remove = fp_remove,
	.driver = {
		.name = "oneplus13-fp",
		.of_match_table = fp_of_match,
		.dev_groups = fp_groups,
	},
};
module_platform_driver(fp_driver);

MODULE_DESCRIPTION("OnePlus 13 fingerprint sensor board driver (stock UFF interface)");
MODULE_LICENSE("GPL");
