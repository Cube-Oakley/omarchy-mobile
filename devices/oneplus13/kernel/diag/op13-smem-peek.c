// SPDX-License-Identifier: GPL-2.0-only
/* Read-only: report SMEM item sizes and partition free space (bring-up). */
#include <linux/module.h>
#include <linux/err.h>
#include <linux/soc/qcom/smem.h>

static int host = 1;
module_param(host, int, 0444);
static int items[8] = { 497 };
static int nitems = 1;
module_param_array(items, int, &nitems, 0444);

static int __init peek_init(void)
{
	int i;
	pr_info("op13-smem-peek: host %d free space %d\n", host, qcom_smem_get_free_space(host));
	for (i = 0; i < nitems; i++) {
		size_t size = 0;
		void *p = qcom_smem_get(host, items[i], &size);
		if (IS_ERR(p))
			pr_info("op13-smem-peek: item %d: error %ld\n", items[i], PTR_ERR(p));
		else
			pr_info("op13-smem-peek: item %d: size %zu phys %pa\n", items[i], size,
				&(phys_addr_t){ qcom_smem_virt_to_phys(p) });
	}
	return -EAGAIN;
}
module_init(peek_init);
MODULE_LICENSE("GPL");
