// SPDX-License-Identifier: GPL-2.0-only
/* Experimental CPH2655 S3910 TouchComm v1 transport/input.
 * Protocol reference: OnePlusOSS modules/devicetree d50b305f7da9e14715a25120a4ac7b1a4b8b97c3,
 * vendor/oplus/kernel/touchpanel/synaptics_hbp/tcm/.
 * No flash, persistent configuration, bootloader or firmware-download commands.
 * Default: identify/application-info only. input_enabled=1 opts into volatile
 * local-coordinate reporting on the attention interrupt (8 ms polling as a
 * fallback). Closing or inhibiting the input device puts the chip into deep
 * sleep with its interrupt off; opening wakes it and rezeroes the baseline,
 * as the vendor resume path does. Left open through a system suspend (the
 * always-on display with its fingerprint sensor on), a touch wakes the
 * phone: the attention line, GPIO 162, is PDC wake interrupt 109.
 *
 * The chip does not sense while the phone sleeps with the display host off,
 * though: a finger on the always-on clock woke nothing (October 19). So with
 * aod_gestures set (the device's sysfs file; the display hook sets it under
 * the always-on clock with its fingerprint sensor on), closing puts the chip
 * in its wakeup gesture mode instead of deep sleep, as stock's driver does
 * with the screen off: it senses on its own, at low power, and reports a
 * finger held on the fingerprint sensor's area (touch-and-hold, down and up)
 * and a double tap. Those come as keys from a second input device, OnePlus 13
 * S3910 touch gestures: KEY_F24 held while the finger is on the sensor,
 * KEY_WAKEUP for the double tap.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/input/mt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>

#define MAX_PAYLOAD 4096
static bool input_enabled;
module_param(input_enabled, bool, 0444);
MODULE_PARM_DESC(input_enabled, "Enable volatile coordinate reports after chip identification");

struct tcm {
    struct spi_device *spi;
    struct gpio_desc *reset, *enable, *attn;
    struct input_dev *input, *gestures;
    struct delayed_work work;
    u8 *rx, *tx, *payload;
    unsigned int length, slots, max_x, max_y, errors;
    int irq;
    bool wake_armed, suspended, deferred, stopped;
    bool gestures_wanted, sensing, held;
    u8 code;
};

static bool wake_debug;
module_param(wake_debug, bool, 0644);
MODULE_PARM_DESC(wake_debug, "Log the wake line's state at each system suspend and resume");

static bool irq_mode = true;
module_param(irq_mode, bool, 0444);
MODULE_PARM_DESC(irq_mode, "Report on the attention interrupt instead of 8 ms polling");

/* The chip's gesture IDs (stock's synaptics_touchcom_func_touch.h). */
#define GESTURE_DOUBLE_TAP  0x01
#define GESTURE_HOLD_DOWN   0x80
#define GESTURE_HOLD_UP     0x81
/* Dynamic configuration (volatile: the chip forgets it at reset). */
#define DC_WAKEUP_GESTURE_MODE  0x09
#define DC_TOUCH_AND_HOLD       0xd4    /* bit 0: the fingerprint area, screen off */
#define DC_GESTURE_TYPE         0xfe    /* bit 0: double tap */

static int read_bytes(struct tcm *t, unsigned int len)
{
    struct spi_transfer x = { .tx_buf = t->tx, .rx_buf = t->rx, .len = len };
    if (len > MAX_PAYLOAD + 3) return -EMSGSIZE;
    memset(t->tx, 0xff, len);
    return spi_sync_transfer(t->spi, &x, 1);
}

static int read_message(struct tcm *t)
{
    int ret = read_bytes(t, 4);
    if (ret) return ret;
    if (t->rx[0] != 0xa5) return -EPROTO;
    t->code = t->rx[1];
    t->length = get_unaligned_le16(t->rx + 2);
    if (t->code == 0 || t->code == 2) { t->length = 0; return 0; }
    if (t->length > MAX_PAYLOAD) return -EMSGSIZE;
    if (!t->length) return 0;
    ret = read_bytes(t, t->length + 3);
    if (ret) return ret;
    if (t->rx[0] != 0xa5 || t->rx[1] != 3 || t->rx[t->length + 2] != 0x5a)
        return -EPROTO;
    memcpy(t->payload, t->rx + 2, t->length);
    return 0;
}

static int command(struct tcm *t, u8 cmd, const u8 *data, unsigned int len)
{
    int ret, i;
    /* Explicitly exclude firmware/flash and persistent config operations. */
    switch (cmd) {
    case 0x02: case 0x05: case 0x06: case 0x20: case 0x23: case 0x24: case 0x26: break;
    case 0x27: case 0x2c: case 0x2d: break; /* rezero, enter/exit deep sleep */
    default: return -EPERM;
    }
    if (len > 512) return -EMSGSIZE;
    t->tx[0] = cmd;
    put_unaligned_le16(len, t->tx + 1);
    if (len) memcpy(t->tx + 3, data, len);
    ret = spi_write(t->spi, t->tx, len + 3);
    if (ret) return ret;
    for (i = 0; i < 100; i++) {
        msleep(20);
        ret = read_message(t);
        if (ret) return ret;
        if (t->code == 1 || (cmd == 2 && t->code == 0x10)) return 0;
        if (t->code > 2 && t->code < 0x10) return -EIO;
    }
    return -ETIMEDOUT;
}

static int set_dc(struct tcm *t, u8 id, u16 value)
{
    u8 data[3] = { id, value & 0xff, value >> 8 };
    return command(t, 0x24, data, sizeof(data));
}

static int get_dc(struct tcm *t, u8 id, u16 *value)
{
    int ret = command(t, 0x23, &id, 1);
    if (!ret && t->length < 2) ret = -EPROTO;
    if (!ret) *value = get_unaligned_le16(t->payload);
    return ret;
}

/* The wakeup gesture mode with the fingerprint area's touch-and-hold on, or
 * both off; in stock's order (the hold and the gesture types, then the mode). */
static int gesture_mode(struct tcm *t, bool en)
{
    u16 hold = 0;
    int ret = get_dc(t, DC_TOUCH_AND_HOLD, &hold);
    if (!ret) ret = set_dc(t, DC_TOUCH_AND_HOLD, (hold & 0xf0) | (en ? 1 : 0));
    if (!ret && en) ret = set_dc(t, DC_GESTURE_TYPE, BIT(0));
    if (!ret) ret = set_dc(t, DC_WAKEUP_GESTURE_MODE, en);
    if (ret) dev_warn(&t->spi->dev, "%s gesture mode: %d (code %02x)\n", en ? "enter" : "leave", ret, t->code);
    return ret;
}

static void release_hold(struct tcm *t)
{
    if (!t->held) return;
    t->held = false;
    input_report_key(t->gestures, KEY_F24, 0);
    input_sync(t->gestures);
}

static void release_contacts(struct tcm *t)
{
    input_mt_sync_frame(t->input);
    input_sync(t->input);
}

static void report_gesture(struct tcm *t, u8 gesture)
{
    if (wake_debug) dev_info(&t->spi->dev, "gesture %02x\n", gesture);
    if (!t->gestures) return;
    if (gesture == GESTURE_HOLD_DOWN && !t->held) {
        t->held = true;
        input_report_key(t->gestures, KEY_F24, 1);
    } else if (gesture == GESTURE_HOLD_UP && t->held) {
        t->held = false;
        input_report_key(t->gestures, KEY_F24, 0);
    } else if (gesture == GESTURE_DOUBLE_TAP) {
        input_report_key(t->gestures, KEY_WAKEUP, 1);
        input_sync(t->gestures);
        input_report_key(t->gestures, KEY_WAKEUP, 0);
    } else {
        return;
    }
    input_sync(t->gestures);
}

static int report_contacts(struct tcm *t)
{
    unsigned int i, seen = 0;
    const u8 *frame = t->payload;
    /* A gesture ID byte, then each slot (the report configuration below). */
    if (t->length == t->slots * 5 + 1) {
        if (frame[0]) report_gesture(t, frame[0]);
        frame++;
    } else if (t->length != t->slots * 5) {
        return -EPROTO;
    }
    /* Sensing gestures (the touchscreen closed): no contacts. */
    if (t->sensing) return 0;
    /* Validate the whole frame before emitting any input events. */
    for (i = 0; i < t->slots; i++) {
        const u8 *p = frame + i * 5;
        unsigned int slot = p[0] & 15, kind = p[0] >> 4;
        if (slot >= t->slots || (seen & BIT(slot))) return -EPROTO;
        seen |= BIT(slot);
        if ((kind == 1 || kind == 2) &&
            (get_unaligned_le16(p + 1) > t->max_x || get_unaligned_le16(p + 3) > t->max_y))
            return -ERANGE;
    }
    for (i = 0; i < t->slots; i++) {
        const u8 *p = frame + i * 5;
        unsigned int kind = p[0] >> 4;
        bool active = kind == 1 || kind == 2;
        input_mt_slot(t->input, p[0] & 15);
        input_mt_report_slot_state(t->input, MT_TOOL_FINGER, active);
        if (active) {
            input_report_abs(t->input, ABS_MT_POSITION_X, get_unaligned_le16(p + 1));
            input_report_abs(t->input, ABS_MT_POSITION_Y, get_unaligned_le16(p + 3));
        }
    }
    release_contacts(t);
    return 0;
}

/* One pass: read and report a pending message. Returns <0 on a fatal stop,
 * 0 when nothing was pending, 1 after handling a message. */
static int service_touch(struct tcm *t)
{
    int ret = 0, active = gpiod_get_value_cansleep(t->attn);
    if (active < 0) ret = active;
    else if (active) {
        ret = read_message(t);
        if (!ret && t->code == 0x11) ret = report_contacts(t);
        else if (!ret && t->code == 0x10) ret = -ECONNRESET;
        else if (!ret && wake_debug) dev_info(&t->spi->dev, "report %02x, %u bytes\n", t->code, t->length);
    }
    if (ret) {
        release_contacts(t);
        dev_warn_ratelimited(&t->spi->dev, "touch read/report failed: %d (code %02x, len %u)\n", ret, t->code, t->length);
        if (++t->errors >= 20) {
            dev_err(&t->spi->dev, "stopping after repeated touch errors\n");
            return -EIO;
        }
        return 1;
    }
    if (active) t->errors = 0;
    return active;
}

static void poll_touch(struct work_struct *work)
{
    struct tcm *t = container_of(to_delayed_work(work), struct tcm, work);
    if (service_touch(t) < 0) return;
    schedule_delayed_work(&t->work, msecs_to_jiffies(8));
}

/* Level-low attention: drain pending messages, bounded, then let the
 * oneshot IRQ re-arm. A stuck line is caught by the error budget; the line
 * then stays off until the touchscreen is closed and opened (the screen off
 * and on), which wakes and rezeroes the chip.
 *
 * Across a system suspend the SPI controller is down while this handler is
 * still called (October 19: "Attempted to sync while suspend", -ESHUTDOWN
 * twenty times, the handler gave up with the line held low, and that wake
 * line ended every later suspend at once: no touch, and no sleep). There the
 * message waits for resume, and the touch stops the suspend. */
static irqreturn_t tcm_irq(int irq, void *data)
{
    struct tcm *t = data;
    int i, ret = 0;
    if (READ_ONCE(t->suspended)) {
        t->deferred = true;
        disable_irq_nosync(irq);
        pm_wakeup_event(&t->spi->dev, 0);
        return IRQ_HANDLED;
    }
    for (i = 0; i < 8; i++) {
        ret = service_touch(t);
        if (ret <= 0) break;
    }
    if (ret < 0) {
        t->stopped = true;
        disable_irq_nosync(irq);
    }
    return IRQ_HANDLED;
}

/* Contacts are reported only while the device is open and not inhibited.
 * Dark (closed): deep sleep, quiet, or sensing gestures with the line on.
 * The line is off on entry; sensing turns it on again. */
static void go_dark(struct tcm *t)
{
    int ret;
    if (t->gestures_wanted && t->irq > 0 && !t->stopped && !gesture_mode(t, true)) {
        t->sensing = true;
        enable_irq(t->irq);
        return;
    }
    ret = command(t, 0x2c, NULL, 0);
    if (ret) dev_warn(&t->spi->dev, "enter deep sleep: %d (code %02x)\n", ret, t->code);
}

static int tcm_open(struct input_dev *input)
{
    struct tcm *t = input_get_drvdata(input);
    int ret = 0;
    /* The line off once, whichever dark state left it on or off. */
    if (t->irq > 0 && t->sensing && !t->stopped) disable_irq(t->irq);
    if (t->sensing) {
        t->sensing = false;
        gesture_mode(t, false);
        release_hold(t);
    } else {
        ret = command(t, 0x2d, NULL, 0);
    }
    if (!ret) ret = command(t, 0x27, NULL, 0);
    if (ret) dev_warn(&t->spi->dev, "wake from deep sleep: %d (code %02x)\n", ret, t->code);
    t->errors = 0;
    t->stopped = false;
    if (t->irq > 0) enable_irq(t->irq);
    else schedule_delayed_work(&t->work, msecs_to_jiffies(8));
    return 0;
}

static void tcm_close(struct input_dev *input)
{
    struct tcm *t = input_get_drvdata(input);
    /* A handler that gave up has disabled the line already: that stands for
     * this close's, so the next open enables it again. */
    if (t->irq > 0) {
        if (!t->stopped) disable_irq(t->irq);
    } else {
        cancel_delayed_work_sync(&t->work);
    }
    release_contacts(t);
    go_dark(t);
}

/* aod_gestures: the dark state's choice (above); applied at once while dark. */
static ssize_t aod_gestures_show(struct device *dev, struct device_attribute *attr, char *buf)
{
    struct tcm *t = spi_get_drvdata(to_spi_device(dev));
    return sysfs_emit(buf, "%d\n", t->gestures_wanted);
}

static ssize_t aod_gestures_store(struct device *dev, struct device_attribute *attr,
                                  const char *buf, size_t count)
{
    struct tcm *t = spi_get_drvdata(to_spi_device(dev));
    bool on;
    int ret = kstrtobool(buf, &on);
    if (ret) return ret;
    if (!t->input) return -ENODEV;
    mutex_lock(&t->input->mutex);
    t->gestures_wanted = on;
    if (!input_device_enabled(t->input) && t->irq > 0 && !t->stopped && on != t->sensing) {
        if (t->sensing) {
            disable_irq(t->irq);
            t->sensing = false;
            gesture_mode(t, false);
            release_hold(t);
            command(t, 0x2c, NULL, 0);
        } else if (!command(t, 0x2d, NULL, 0)) {
            go_dark(t);
        }
    }
    mutex_unlock(&t->input->mutex);
    return count;
}
static DEVICE_ATTR_RW(aod_gestures);

static struct attribute *tcm_attrs[] = { &dev_attr_aod_gestures.attr, NULL };
ATTRIBUTE_GROUPS(tcm);

/* A touch wakes the system only while the touchscreen is in use (open and
 * not inhibited) or sensing gestures in the dark. */
static int tcm_suspend(struct device *dev)
{
    struct tcm *t = spi_get_drvdata(to_spi_device(dev));
    bool active;
    if (!t || !t->input || t->irq <= 0) return 0;
    WRITE_ONCE(t->suspended, true);
    if (!device_may_wakeup(dev)) return 0;
    mutex_lock(&t->input->mutex);
    active = input_device_enabled(t->input);
    mutex_unlock(&t->input->mutex);
    /* Never a line the handler gave up on: held low, it wakes at once. */
    t->wake_armed = (active || t->sensing) && !READ_ONCE(t->stopped) && !enable_irq_wake(t->irq);
    if (wake_debug)
        dev_info(dev, "suspend: active %d, wake armed %d, attention %d\n",
                 active, t->wake_armed, gpiod_get_value(t->attn));
    return 0;
}

/* The bus is back (its controller resumes before this device). A handler
 * still running is waited for, then a message it left is read. */
static int tcm_resume(struct device *dev)
{
    struct tcm *t = spi_get_drvdata(to_spi_device(dev));
    if (!t || !t->input || t->irq <= 0) return 0;
    if (t->wake_armed) {
        disable_irq_wake(t->irq);
        t->wake_armed = false;
    }
    disable_irq(t->irq);
    if (wake_debug)
        dev_info(dev, "resume: deferred %d, attention %d\n", t->deferred, gpiod_get_value(t->attn));
    WRITE_ONCE(t->suspended, false);
    if (t->deferred) {
        t->deferred = false;
        enable_irq(t->irq);
    }
    enable_irq(t->irq);
    return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(tcm_pm, tcm_suspend, tcm_resume);

static void no_wakeup(void *data)
{
    device_init_wakeup(data, false);
}

static void stop_work(void *data)
{
    struct tcm *t = data;
    cancel_delayed_work_sync(&t->work);
}

static void power_off(void *data)
{
    struct tcm *t = data;
    gpiod_set_value_cansleep(t->reset, 1);
    gpiod_set_value_cansleep(t->enable, 0);
}

static int tcm_probe(struct spi_device *spi)
{
    struct device *dev = &spi->dev;
    struct tcm *t;
    unsigned int max_config;
    int ret;
    /* The gesture ID (8 bits), then for each object its index and class
     * (4 bits each), x and y (16 bits each). */
    u8 config[512] = { 0x10, 8, 2, 6, 4, 7, 4, 8, 16, 9, 16, 3, 0 };
    const u8 hbp_report = 0x23, touch_report = 0x11, lbp[] = { 0x11, 2, 0 };
    if (!of_machine_is_compatible("oneplus,dodge")) return -ENODEV;
    t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
    if (!t) return -ENOMEM;
    t->spi = spi;
    spi_set_drvdata(spi, t);
    t->rx = devm_kmalloc(dev, MAX_PAYLOAD + 3, GFP_KERNEL);
    t->tx = devm_kmalloc(dev, MAX_PAYLOAD + 3, GFP_KERNEL);
    t->payload = devm_kmalloc(dev, MAX_PAYLOAD, GFP_KERNEL);
    if (!t->rx || !t->tx || !t->payload) return -ENOMEM;
    t->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
    if (IS_ERR(t->reset)) return dev_err_probe(dev, PTR_ERR(t->reset), "reset GPIO\n");
    t->enable = devm_gpiod_get(dev, "enable", GPIOD_OUT_LOW);
    if (IS_ERR(t->enable)) return dev_err_probe(dev, PTR_ERR(t->enable), "enable GPIO\n");
    t->attn = devm_gpiod_get(dev, "interrupt", GPIOD_IN);
    if (IS_ERR(t->attn)) return dev_err_probe(dev, PTR_ERR(t->attn), "attention GPIO\n");
    ret = devm_regulator_get_enable(dev, "vdd");
    if (ret) return dev_err_probe(dev, ret, "1.8V supply\n");
    ret = devm_add_action_or_reset(dev, power_off, t);
    if (ret) return ret;
    gpiod_set_value_cansleep(t->enable, 1);
    msleep(200);
    gpiod_set_value_cansleep(t->reset, 1);
    msleep(10);
    gpiod_set_value_cansleep(t->reset, 0);
    msleep(80);
    ret = read_message(t);
    if (!ret && t->code != 0x10) ret = command(t, 2, NULL, 0);
    if (ret) return dev_err_probe(dev, ret, "identify transport (code %02x)\n", t->code);
    if (t->length < 24 || t->payload[1] != 1 || memcmp(t->payload + 2, "S3910", 5))
        return dev_err_probe(dev, -ENODEV, "unexpected chip or firmware mode\n");
    dev_info(dev, "TCM v1 %.16s application build %u; input_enabled=%d\n",
             t->payload + 2, get_unaligned_le32(t->payload + 18), input_enabled);
    ret = command(t, 0x20, NULL, 0);
    if (ret) return dev_err_probe(dev, ret, "application info\n");
    if (t->length < 40 || get_unaligned_le16(t->payload + 2)) return -EPROTO;
    max_config = get_unaligned_le16(t->payload + 12);
    t->max_x = get_unaligned_le16(t->payload + 32);
    t->max_y = get_unaligned_le16(t->payload + 34);
    t->slots = get_unaligned_le16(t->payload + 36);
    dev_info(dev, "application geometry %ux%u, %u slots, report config %u\n", t->max_x, t->max_y, t->slots, max_config);
    if (!input_enabled) return 0;
    if (!t->slots || t->slots > 10 || !t->max_x || !t->max_y || max_config < 11 || max_config > sizeof(config)) return -EINVAL;
    ret = command(t, 0x06, &hbp_report, 1);
    if (!ret) ret = command(t, 0x24, lbp, sizeof(lbp));
    if (!ret) ret = command(t, 0x26, config, max_config);
    if (!ret) ret = command(t, 0x05, &touch_report, 1);
    if (ret) return dev_err_probe(dev, ret, "volatile touch report setup\n");
    t->input = devm_input_allocate_device(dev);
    if (!t->input) return -ENOMEM;
    t->input->name = "OnePlus 13 S3910 native touch";
    t->input->id.bustype = BUS_SPI;
    input_set_abs_params(t->input, ABS_MT_POSITION_X, 0, t->max_x, 0, 0);
    input_set_abs_params(t->input, ABS_MT_POSITION_Y, 0, t->max_y, 0, 0);
    ret = input_mt_init_slots(t->input, t->slots, INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
    if (ret) return ret;
    input_set_drvdata(t->input, t);
    t->gestures = devm_input_allocate_device(dev);
    if (!t->gestures) return -ENOMEM;
    t->gestures->name = "OnePlus 13 S3910 touch gestures";
    t->gestures->id.bustype = BUS_SPI;
    input_set_capability(t->gestures, EV_KEY, KEY_F24);
    input_set_capability(t->gestures, EV_KEY, KEY_WAKEUP);
    ret = input_register_device(t->gestures);
    if (ret) return ret;
    t->input->open = tcm_open;
    t->input->close = tcm_close;
    INIT_DELAYED_WORK(&t->work, poll_touch);
    ret = devm_add_action_or_reset(dev, stop_work, t);
    if (ret) return ret;
    if (irq_mode) {
        int irq = gpiod_to_irq(t->attn);
        if (irq > 0)
            ret = devm_request_threaded_irq(dev, irq, NULL, tcm_irq,
                IRQF_ONESHOT | IRQF_NO_AUTOEN |
                (gpiod_is_active_low(t->attn) ? IRQF_TRIGGER_LOW : IRQF_TRIGGER_HIGH),
                "oneplus13-touch", t);
        if (irq > 0 && !ret) t->irq = irq;
        else dev_warn(dev, "attention IRQ unavailable (%d/%d); polling\n", irq, ret);
    }
    if (t->irq > 0) {
        device_init_wakeup(dev, true);
        ret = devm_add_action_or_reset(dev, no_wakeup, dev);
        if (ret) return ret;
    }
    ret = input_register_device(t->input);
    if (ret) return ret;
    dev_info(dev, "reporting on %s\n", t->irq > 0 ? "the attention interrupt" : "8 ms polling");
    return 0;
}

static const struct of_device_id tcm_of_match[] = {
    { .compatible = "omarchy,s3910-probe" }, { }
};
MODULE_DEVICE_TABLE(of, tcm_of_match);
static const struct spi_device_id tcm_spi_ids[] = {
    { "s3910-probe", 0 }, { }
};
MODULE_DEVICE_TABLE(spi, tcm_spi_ids);
static struct spi_driver tcm_driver = {
    .driver = { .name = "oneplus13-tcm", .of_match_table = tcm_of_match, .pm = pm_sleep_ptr(&tcm_pm),
                .dev_groups = tcm_groups },
    .probe = tcm_probe,
    .id_table = tcm_spi_ids,
};
module_spi_driver(tcm_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Bounded OnePlus 13 S3910 native touch bring-up");
