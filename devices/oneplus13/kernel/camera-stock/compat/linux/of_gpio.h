/* SPDX-License-Identifier: GPL-2.0-only */
/* Mainline probe shim: legacy GPIO numbers from a node's "gpios" list. */
#ifndef _COMPAT_OF_GPIO_H
#define _COMPAT_OF_GPIO_H
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/of.h>

static inline int cam_compat_of_gpio_count(const struct device_node *np)
{
	return of_count_phandle_with_args(np, "gpios", "#gpio-cells");
}

static inline int cam_compat_of_get_named_gpio(const struct device_node *np,
					       const char *propname, int index)
{
	struct gpio_desc *desc;
	int gpio;

	/* fwnode lookups take the property's prefix: "gpios" has none. */
	desc = fwnode_gpiod_get_index(of_fwnode_handle((struct device_node *)np),
				      strcmp(propname, "gpios") ? propname : NULL,
				      index, GPIOD_ASIS, "cam-probe");
	if (IS_ERR(desc))
		return PTR_ERR(desc);
	gpio = desc_to_gpio(desc);
	gpiod_put(desc);		/* the driver requests the number itself */
	return gpio;
}

#define of_gpio_count(np)			cam_compat_of_gpio_count(np)
#define of_get_named_gpio(np, name, idx)	cam_compat_of_get_named_gpio(np, name, idx)
#define of_get_gpio(np, idx)			cam_compat_of_get_named_gpio(np, "gpios", idx)
#endif
