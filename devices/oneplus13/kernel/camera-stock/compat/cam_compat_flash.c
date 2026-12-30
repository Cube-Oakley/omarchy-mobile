// SPDX-License-Identifier: GPL-2.0-only
/*
 * Mainline probe: downstream's QTI flash LED driver (leds-qti-flash) takes
 * camera.ko's flash triggers and prepares the PMIC flash for them. Mainline's
 * leds-qcom-flash does neither: preparing succeeds (the available current is
 * stock's per-LED maximum), and cam_compat_flash_event() turns the triggers
 * into calls on mainline's flash LED, which drives both channels as one.
 *
 * The triggers give each channel's torch current (torchN_trigger) or flash
 * current (flashN_trigger) in mA; the switch trigger then turns the light on
 * or off (cam_flash_core.c). On: a strobe at the channels' summed flash
 * current, or else the torch at their torch current. Off: both off.
 */
#include <linux/leds-qti-flash.h>
#include <linux/led-class-flash.h>
#include <linux/minmax.h>
#include <linux/mutex.h>
#include <linux/rwsem.h>
#include <linux/string.h>

/* drivers/leds/leds.h; exported by led-core */
extern struct rw_semaphore leds_list_lock;
extern struct list_head leds_list;

#define CAM_FLASH_LED		"white:flash"
#define CAM_FLASH_CHANNELS	2
/* The LED's led-max-microamp (sm8750-oneplus13-slider.dts): the torch's
 * current at max_brightness. */
#define CAM_TORCH_MAX_UA	500000

static DEFINE_MUTEX(cam_flash_lock);
static u32 cam_flash_ma[CAM_FLASH_CHANNELS], cam_torch_ma[CAM_FLASH_CHANNELS];
static bool cam_flash_strobing;

int qti_flash_led_prepare(struct led_trigger *trig, int options, int *max_current)
{
	if ((options & QUERY_MAX_AVAIL_CURRENT) && max_current)
		*max_current = 1500;	/* mA, stock's qcom,max-current-ma */
	return 0;
}

int qti_flash_led_set_param(struct led_trigger *trig, struct flash_led_param param)
{
	return 0;
}

/* Looked up for each switch: leds-qcom-flash owns it. By its device's name:
 * led_classdev.name is not set for every LED. */
static struct led_classdev *cam_flash_led(void)
{
	struct led_classdev *led, *found = NULL;

	down_read(&leds_list_lock);
	list_for_each_entry(led, &leds_list, node)
		if (led->dev && !strcmp(dev_name(led->dev), CAM_FLASH_LED)) {
			found = led;
			break;
		}
	up_read(&leds_list_lock);
	return found;
}

static void cam_flash_switch(bool on)
{
	struct led_classdev *led = cam_flash_led();
	struct led_classdev_flash *fled;
	u32 flash_ua = 0, torch_ua = 0;
	int ch;

	if (!led)
		return;
	fled = (led->flags & LED_DEV_CAP_FLASH) ? lcdev_to_flcdev(led) : NULL;
	for (ch = 0; ch < CAM_FLASH_CHANNELS; ch++) {
		flash_ua += cam_flash_ma[ch] * 1000;
		torch_ua += cam_torch_ma[ch] * 1000;
	}
	if (cam_flash_strobing) {
		led_set_flash_strobe(fled, false);
		cam_flash_strobing = false;
	}
	if (!on) {
		led_set_brightness(led, LED_OFF);
		return;
	}
	if (flash_ua && fled) {
		led_set_flash_timeout(fled, fled->timeout.max);
		led_set_flash_brightness(fled, min(flash_ua, fled->brightness.max));
		cam_flash_strobing = !led_set_flash_strobe(fled, true);
	} else if (torch_ua) {
		led_set_brightness(led, DIV_ROUND_UP(min_t(u32, torch_ua, CAM_TORCH_MAX_UA) *
						     (u64)led->max_brightness, CAM_TORCH_MAX_UA));
	}
}

void cam_compat_flash_event(struct led_trigger *trig, int value)
{
	int ch;

	if (!trig || !trig->name)
		return;
	mutex_lock(&cam_flash_lock);
	if (sscanf(trig->name, "flash%d", &ch) == 1 && ch >= 0 && ch < CAM_FLASH_CHANNELS)
		cam_flash_ma[ch] = value;
	else if (sscanf(trig->name, "torch%d", &ch) == 1 && ch >= 0 && ch < CAM_FLASH_CHANNELS)
		cam_torch_ma[ch] = value;
	else if (!strncmp(trig->name, "switch", 6))
		cam_flash_switch(value != 0);
	mutex_unlock(&cam_flash_lock);
}
