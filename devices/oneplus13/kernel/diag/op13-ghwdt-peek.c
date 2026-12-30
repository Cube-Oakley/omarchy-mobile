// SPDX-License-Identifier: GPL-2.0-only
/*
 * Bring-up: raw replies of the Gunyah watchdog SMCCC calls (vendor hyp
 * service, functions 5-8, as drivers/watchdog/gunyah_wdt.c uses them). With
 * enable=1 it sets bark and bite times, enables, prints STATUS for a few
 * seconds without pinging (spin=1: on a CPU with interrupts off that never
 * idles), then disables again. Never leaves it running. hang_s=N instead
 * spins with interrupts off for N seconds (the recovery chain test).
 */
#include <linux/arm-smccc.h>
#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/module.h>

#define GH_WDT(fn) ARM_SMCCC_CALL_VAL(ARM_SMCCC_FAST_CALL, ARM_SMCCC_SMC_32, \
				      ARM_SMCCC_OWNER_VENDOR_HYP, fn)
static bool enable;
module_param(enable, bool, 0444);
static uint bark_ms = 3000, bite_ms = 30000, watch_s = 5;
static uint hang_s;
module_param(hang_s, uint, 0444);
static bool spin, pinger;
module_param(spin, bool, 0444);
module_param(pinger, bool, 0444);

/* pinger=1: another CPU pings every 500 ms while this one spins. */
static int ping_thread(void *data)
{
	struct arm_smccc_res r;

	while (!kthread_should_stop()) {
		arm_smccc_1_1_smc(GH_WDT(7), 0, 0, &r);
		msleep(500);
	}
	return 0;
}
module_param(bark_ms, uint, 0444);
module_param(bite_ms, uint, 0444);
module_param(watch_s, uint, 0444);

static void call(const char *name, u32 fn, unsigned long a1, unsigned long a2)
{
	struct arm_smccc_res r;

	arm_smccc_1_1_smc(GH_WDT(fn), a1, a2, &r);
	pr_info("op13-ghwdt: %s(%#lx, %#lx) -> %#lx %#lx %#lx %#lx\n",
		name, a1, a2, r.a0, r.a1, r.a2, r.a3);
}

static int __init peek_init(void)
{
	uint i;

	if (hang_s) {
		/* A hard lockup for the recovery chain, without SMCs. */
		unsigned long flags;

		pr_info("op13-ghwdt: hard lockup on CPU %d for %u s\n",
			raw_smp_processor_id(), hang_s);
		local_irq_save(flags);
		for (i = 0; i < hang_s * 10; i++)
			mdelay(100);
		local_irq_restore(flags);
		return -EAGAIN;
	}
	call("status", 6, 0, 0);
	if (!enable)
		return -EAGAIN;
	call("control-off", 5, 2, 0);
	call("set-time", 8, bark_ms, bite_ms);
	call("control-on", 5, 3, 0);
	if (spin) {
		/* This CPU never idles: interrupts off, busy waiting. */
		struct task_struct *t = NULL;
		unsigned long flags;

		if (pinger) {
			t = kthread_create(ping_thread, NULL, "ghwdt-ping");
			if (!IS_ERR(t)) {
				kthread_bind(t, (raw_smp_processor_id() + 1) % num_online_cpus());
				wake_up_process(t);
			} else {
				t = NULL;
			}
			msleep(100);
		}
		pr_info("op13-ghwdt: spinning on CPU %d\n", raw_smp_processor_id());
		local_irq_save(flags);
		for (i = 0; i < watch_s * 2; i++) {
			mdelay(500);
			call("status", 6, 0, 0);
		}
		local_irq_restore(flags);
		if (t)
			kthread_stop(t);
	} else {
		for (i = 0; i < watch_s * 2; i++) {
			msleep(500);
			call("status", 6, 0, 0);
		}
	}
	call("control-off", 5, 2, 0);
	call("status", 6, 0, 0);
	return -EAGAIN;
}
module_init(peek_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Gunyah watchdog SMC replies and recovery tests");
