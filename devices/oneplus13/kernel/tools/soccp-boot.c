// SPDX-License-Identifier: GPL-2.0
/*
 * soccp-boot: bring-up tool. Loads stock's soccp.mbn into the SoCCP (PAS id
 * 51, its carveout at 0x9ec00000) and starts it, as the vendor kernel does
 * at boot. The bootloader leaves an early SoCCP image running in D0 with no
 * bus vote of its own, and the first wake from DDR low power then hangs the
 * SoC; the vendor image parks itself in D3 (armada-os found this on another
 * SM8750 phone, commit b8b8632; on the OnePlus 13 the register read D0 on
 * October 19). The SoCCP reports its state in TCSR 0x1fda000: 2 D0, 4 D1,
 * 8 D3. The result stays readable in the dstate parameter.
 *   insmod soccp-boot.ko fw=qcom/sm8750/oneplus13/soccp.mbn
 */
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/firmware/qcom/qcom_pas.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/soc/qcom/mdt_loader.h>

#define SOCCP_PAS_ID	51
#define SOCCP_MEM_PHYS	0x9ec00000
#define SOCCP_MEM_SIZE	0x180000
#define SOCCP_DSTATE	0x1fda000
#define SOCCP_D3	BIT(3)

static char *fw = "qcom/sm8750/oneplus13/soccp.mbn";
module_param(fw, charp, 0444);
static uint wait_ms = 3000;
module_param(wait_ms, uint, 0444);
/* The D-state before the load and after it (the result). */
static uint before, dstate;
module_param(before, uint, 0444);
module_param(dstate, uint, 0444);

static int __init soccp_boot_init(void)
{
	struct platform_device *pdev;
	const struct firmware *firmware;
	void __iomem *dreg, *mem;
	unsigned long end;
	phys_addr_t reloc;
	int ret;

	dreg = ioremap(SOCCP_DSTATE, 4);
	if (!dreg)
		return -ENOMEM;
	before = dstate = readl(dreg);
	pr_info("soccp-boot: D-state 0x%x before the load\n", before);
	if (!qcom_pas_supported(SOCCP_PAS_ID)) {
		pr_err("soccp-boot: PAS id %d not supported\n", SOCCP_PAS_ID);
		ret = -ENODEV;
		goto unmap_dreg;
	}
	pdev = platform_device_register_simple("soccp-boot", -1, NULL, 0);
	if (IS_ERR(pdev)) {
		ret = PTR_ERR(pdev);
		goto unmap_dreg;
	}
	ret = request_firmware(&firmware, fw, &pdev->dev);
	if (ret) {
		pr_err("soccp-boot: %s: %d\n", fw, ret);
		goto unregister;
	}
	mem = ioremap_wc(SOCCP_MEM_PHYS, SOCCP_MEM_SIZE);
	if (!mem) {
		ret = -ENOMEM;
		goto release;
	}
	ret = qcom_mdt_load(&pdev->dev, firmware, fw, SOCCP_PAS_ID, mem,
			    SOCCP_MEM_PHYS, SOCCP_MEM_SIZE, &reloc);
	iounmap(mem);
	if (ret) {
		pr_err("soccp-boot: load: %d\n", ret);
		goto release;
	}
	ret = qcom_pas_auth_and_reset(SOCCP_PAS_ID);
	if (ret) {
		pr_err("soccp-boot: auth and reset: %d\n", ret);
		goto release;
	}
	end = jiffies + msecs_to_jiffies(wait_ms);
	do {
		dstate = readl(dreg);
		if (dstate & SOCCP_D3)
			break;
		msleep(10);
	} while (time_before(jiffies, end));
	pr_info("soccp-boot: D-state 0x%x after the load (%s)\n", dstate,
		dstate & SOCCP_D3 ? "D3, parked" : "not D3");
release:
	release_firmware(firmware);
unregister:
	platform_device_unregister(pdev);
unmap_dreg:
	iounmap(dreg);
	return ret;
}

static void __exit soccp_boot_exit(void)
{
}

module_init(soccp_boot_init);
module_exit(soccp_boot_exit);
MODULE_DESCRIPTION("Start stock's SoCCP image so it parks in D3 (bring-up)");
MODULE_LICENSE("GPL");
