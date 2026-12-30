// SPDX-License-Identifier: GPL-2.0-only
/* Enable the stock CDSP firmware on the checked CPH2655 reserved-memory map.
 * Reboot to remove: remoteproc and GLINK retain references to the overlay.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_reserved_mem.h>

#include "cdsp_probe_overlay.h"

static bool apply;
module_param(apply, bool, 0444);
MODULE_PARM_DESC(apply, "Boot CDSP after checking its registered stock reservations");
static int overlay_id;

static const struct {
	const char *path;
	resource_size_t base, size;
} regions[] = {
	{ "/reserved-memory/cdsp@9d200000", 0x9d200000, 0x1900000 },
	{ "/reserved-memory/q6-cdsp-dtb@9eb00000", 0x9eb00000, 0x80000 },
	{ "/reserved-memory/global-sync@82600000", 0x82600000, 0x100000 },
};

static int __init cdsp_probe_init(void)
{
	struct device_node *cdsp, *region, *ref;
	struct resource res;
	bool valid;
	int i, ret = -EINVAL;

	if (!apply || !of_machine_is_compatible("oneplus,cph2655-omarchy-probe"))
		return -EPERM;
	cdsp = of_find_node_by_path("/soc@0/remoteproc@32300000");
	if (!cdsp)
		return -ENODEV;
	if (of_device_is_available(cdsp) || of_node_check_flag(cdsp, OF_POPULATED)) {
		ret = -EBUSY;
		goto put;
	}
	if (!of_device_is_compatible(cdsp, "qcom,sm8750-cdsp-pas") ||
	    of_address_to_resource(cdsp, 0, &res) ||
	    res.start != 0x32300000 || resource_size(&res) != 0x10000)
		goto put;
	if (of_property_count_u32_elems(cdsp, "memory-region") != ARRAY_SIZE(regions))
		goto put;
	for (i = 0; i < ARRAY_SIZE(regions); i++) {
		region = of_find_node_by_path(regions[i].path);
		ref = of_parse_phandle(cdsp, "memory-region", i);
		valid = region && ref == region && of_property_present(region, "no-map") &&
			!of_reserved_mem_region_to_resource(cdsp, i, &res) &&
			res.start == regions[i].base && resource_size(&res) == regions[i].size;
		of_node_put(ref);
		of_node_put(region);
		if (!valid) {
			pr_err("cdsp-probe: reservation %d is absent or differs; prepare the boot DT with --cdsp\n", i);
			goto put;
		}
	}
	region = of_get_child_by_name(cdsp, "glink-edge");
	ref = of_get_child_by_name(region, "fastrpc");
	valid = ref && !of_node_check_flag(ref, OF_POPULATED);
	of_node_put(ref);
	of_node_put(region);
	if (!valid)
		goto put;
	ret = of_overlay_fdt_apply(cdsp_probe_overlay, sizeof(cdsp_probe_overlay),
				   &overlay_id, NULL);
	if (!ret)
		pr_info("cdsp-probe: enabled CDSP, FastRPC disabled, overlay %d; reboot to remove\n", overlay_id);
put:
	of_node_put(cdsp);
	return ret;
}

module_init(cdsp_probe_init);
/* Deliberately no module_exit: never force-unload an applied OF overlay. */
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Guarded OnePlus 13 CDSP boot diagnostic, without FastRPC");
