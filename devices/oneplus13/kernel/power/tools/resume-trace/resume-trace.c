// SPDX-License-Identifier: GPL-2.0
/*
 * resume-trace: bring-up tool. Leaves resume-progress breadcrumbs in the
 * PMK8550 RTC's alarm register (alarm_rw 0x6240, kept across warm resets):
 * 0xa5000021 syscore resume (first Linux code after the firmware returns),
 * ...22 our device's resume_noirq, ...23 resume_early, ...24 resume, ...25
 * the post-suspend notifier. Written on the resume path only, after the
 * wake alarm has fired (writing it earlier would move the wake). At load it
 * prints what the previous boot left there: a crumb, or an ordinary alarm
 * time when no Linux resume code ran.
 *   insmod resume-trace.ko
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/spmi.h>
#include <linux/suspend.h>
#include <linux/syscore_ops.h>
#include <linux/unaligned.h>

static char *rtc = "c400000.spmi:pmic@0:rtc@6100";
module_param(rtc, charp, 0444);
#define ALARM_RW	0x6240
#define MAGIC		0xa5000000

static struct spmi_device *pmic;
static struct platform_device *pdev;

static void crumb(u32 stage)
{
	u8 b[4];

	put_unaligned_le32(MAGIC | stage, b);
	spmi_ext_register_writel(pmic, ALARM_RW, b, sizeof(b));
}

static void rt_syscore_resume(void *data) { crumb(0x21); }
static const struct syscore_ops rt_syscore_ops = { .resume = rt_syscore_resume };
static struct syscore rt_syscore = { .ops = &rt_syscore_ops };

static int rt_resume_noirq(struct device *dev) { crumb(0x22); return 0; }
static int rt_resume_early(struct device *dev) { crumb(0x23); return 0; }
static int rt_resume(struct device *dev) { crumb(0x24); return 0; }
static const struct dev_pm_ops rt_pm = {
	.resume_noirq = rt_resume_noirq,
	.resume_early = rt_resume_early,
	.resume = rt_resume,
};
static struct platform_driver rt_driver = {
	.driver = { .name = "resume-trace", .pm = &rt_pm },
};

static int rt_notify(struct notifier_block *nb, unsigned long event, void *unused)
{
	if (event == PM_POST_SUSPEND)
		crumb(0x25);
	return NOTIFY_DONE;
}
static struct notifier_block rt_nb = { .notifier_call = rt_notify };

static int __init rt_init(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, rtc);
	u8 b[4];
	int ret;

	if (!dev)
		return -ENODEV;
	pmic = to_spmi_device(dev->parent);
	put_device(dev);
	ret = spmi_ext_register_readl(pmic, ALARM_RW, b, sizeof(b));
	if (ret)
		return ret;
	pr_info("resume-trace: alarm register holds %#010x%s\n", get_unaligned_le32(b),
		(get_unaligned_le32(b) & 0xff000000) == MAGIC ? " (a breadcrumb)" : "");
	ret = platform_driver_register(&rt_driver);
	if (ret)
		return ret;
	pdev = platform_device_register_simple("resume-trace", -1, NULL, 0);
	if (IS_ERR(pdev)) {
		platform_driver_unregister(&rt_driver);
		return PTR_ERR(pdev);
	}
	register_syscore(&rt_syscore);
	register_pm_notifier(&rt_nb);
	return 0;
}

static void __exit rt_exit(void)
{
	unregister_pm_notifier(&rt_nb);
	unregister_syscore(&rt_syscore);
	platform_device_unregister(pdev);
	platform_driver_unregister(&rt_driver);
}

module_init(rt_init);
module_exit(rt_exit);
MODULE_DESCRIPTION("Resume breadcrumbs in the PMIC RTC alarm register (bring-up)");
MODULE_LICENSE("GPL");
