// SPDX-License-Identifier: GPL-2.0-only
/*
 * Mainline probe: camera_extension.ko's side of the compat layer. The IIO
 * consumer API (its thermistor reads) is in a symbol namespace on 7.x.
 */
#include <linux/module.h>

MODULE_IMPORT_NS("IIO_CONSUMER");
