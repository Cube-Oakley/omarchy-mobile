// SPDX-License-Identifier: GPL-2.0
/*
 * clk-off: turn off clocks the boot left running with no consumer
 * (clk_ignore_unused keeps them on). Each "provider:id" pair names a
 * clock by its controller's compatible and its devicetree id; an enable
 * and a disable leave the hardware at the use count of zero, off.
 * Diagnostic for the DDR-sleep reset (October 22).
 *
 *   insmod clk-off.ko clocks=sm8750-gcc,13,sm8750-gpucc,4
 * hold=1 keeps them on until rmmod instead: with XO (RPMh bi_tcxo) held,
 *   insmod clk-off.ko hold=1 clocks=sm8750-rpmh-clk,0
 * quiet DDR sleeps stopped resetting the SoC (docs/power.md, October 22).
 */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/of.h>

static char *clocks[16];
static int nclocks;
module_param_array(clocks, charp, &nclocks, 0444);
/* hold=1: keep the clocks enabled until the module is removed instead. */
static bool hold;
module_param(hold, bool, 0444);
static struct clk *held[8];
static int nheld;
MODULE_PARM_DESC(clocks, "controller,id pairs to turn off (controller: its compatible after qcom,)");

static int __init clk_off_init(void)
{
	int i;

	for (i = 0; i + 1 < nclocks; i += 2) {
		struct of_phandle_args spec = { .args_count = 1 };
		char compatible[64];
		struct clk *clk;
		unsigned int id;
		int ret;

		if (kstrtouint(clocks[i + 1], 0, &id))
			continue;
		snprintf(compatible, sizeof(compatible), "qcom,%s", clocks[i]);
		spec.np = of_find_compatible_node(NULL, NULL, compatible);
		if (!spec.np) {
			pr_info("clk-off: no %s\n", clocks[i]);
			continue;
		}
		spec.args[0] = id;
		clk = of_clk_get_from_provider(&spec);
		of_node_put(spec.np);
		if (IS_ERR(clk)) {
			pr_info("clk-off: %s %u: %ld\n", clocks[i], id, PTR_ERR(clk));
			continue;
		}
		ret = clk_prepare_enable(clk);
		if (!ret && hold && nheld < ARRAY_SIZE(held)) {
			pr_info("clk-off: %s %u (%s) held on\n", clocks[i], id, __clk_get_name(clk));
			held[nheld++] = clk;
			continue;
		}
		if (!ret)
			clk_disable_unprepare(clk);
		pr_info("clk-off: %s %u (%s) %s, now %s\n", clocks[i], id, __clk_get_name(clk),
			ret ? "could not be enabled" : "turned off",
			__clk_is_enabled(clk) ? "on" : "off");
		clk_put(clk);
	}
	return 0;
}

static void __exit clk_off_exit(void)
{
	while (nheld) {
		clk_disable_unprepare(held[--nheld]);
		clk_put(held[nheld]);
	}
}

module_init(clk_off_init);
module_exit(clk_off_exit);
MODULE_DESCRIPTION("Turn off clocks left running with no consumer");
MODULE_LICENSE("GPL");
