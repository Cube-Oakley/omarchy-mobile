// SPDX-License-Identifier: GPL-2.0-only
/*
 * Mainline probe: SM8750's camera NoC QoS registers belong to TrustZone and
 * stock's driver programs them with an SCM call (camera service 0x18, call
 * 0x0a) that only the downstream qcom_scm exports. The same SiP call, made
 * as mainline's qcom_scm makes its own (SMCCC, yielding, SMC64, a6 quirk);
 * a SmartQoS payload goes in TZ memory (an SHM bridge in this kernel).
 */
#include <linux/arm-smccc.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/firmware/qcom/qcom_tzmem.h>
#include <linux/mutex.h>
#include <linux/printk.h>
#include <linux/string.h>

#define CAM_SCM_FN_CAMNOC_QOS	ARM_SMCCC_CALL_VAL(ARM_SMCCC_STD_CALL, ARM_SMCCC_SMC_64, \
						   ARM_SMCCC_OWNER_SIP, (0x18 << 8) | 0x0a)
/* Three arguments: the use case, the payload (read-write buffer), its size. */
#define CAM_SCM_QOS_ARGINFO	(3 | (2 << 6))
#define CAM_SCM_FN_WAITQ_RESUME	ARM_SMCCC_CALL_VAL(ARM_SMCCC_STD_CALL, ARM_SMCCC_SMC_64, \
						   ARM_SMCCC_OWNER_SIP, (0x24 << 8) | 0x02)
#define CAM_SCM_INTERRUPTED	1
#define CAM_SCM_WAITQ_SLEEP	2
#define CAM_SCM_EBUSY		-12

static DEFINE_MUTEX(cam_scm_lock);
static struct qcom_tzmem_pool *cam_scm_pool;

/* One SMC, re-entered while TrustZone reports it interrupted. */
static void cam_scm_smc(unsigned long fn, unsigned long arginfo, unsigned long a2,
			unsigned long a3, unsigned long a4, struct arm_smccc_res *res)
{
	struct arm_smccc_quirk quirk = { .id = ARM_SMCCC_QUIRK_QCOM_A6 };
	unsigned long a0 = fn;

	quirk.state.a6 = 0;
	do {
		arm_smccc_smc_quirk(a0, arginfo, a2, a3, a4, 0, quirk.state.a6, 0, res, &quirk);
		if (res->a0 == CAM_SCM_INTERRUPTED)
			a0 = res->a0;
	} while (res->a0 == CAM_SCM_INTERRUPTED);
}

int qcom_scm_camera_update_camnoc_qos(uint32_t use_case_id, uint32_t qos_cnt,
				      struct qcom_scm_camera_qos *qos)
{
	size_t size = qos_cnt * sizeof(*qos);
	struct arm_smccc_res res;
	phys_addr_t phys = 0;
	void *payload = NULL;
	int busy = 0, ret = 0;

	if (qos_cnt > QCOM_SCM_CAMERA_MAX_QOS_CNT || (qos_cnt && !qos))
		return -EINVAL;

	mutex_lock(&cam_scm_lock);
	if (use_case_id && size) {
		if (!cam_scm_pool) {
			struct qcom_tzmem_pool_config config = {
				.policy = QCOM_TZMEM_POLICY_STATIC,
				.initial_size = PAGE_SIZE,
			};
			struct qcom_tzmem_pool *pool = qcom_tzmem_pool_new(&config);

			if (IS_ERR(pool)) {
				ret = PTR_ERR(pool);
				goto out;
			}
			cam_scm_pool = pool;
		}
		payload = qcom_tzmem_alloc(cam_scm_pool, size, GFP_KERNEL);
		if (!payload) {
			ret = -ENOMEM;
			goto out;
		}
		memcpy(payload, qos, size);
		phys = qcom_tzmem_to_phys(payload);
	} else {
		size = 0;
	}

	for (;;) {
		cam_scm_smc(CAM_SCM_FN_CAMNOC_QOS, CAM_SCM_QOS_ARGINFO, use_case_id, phys, size,
			    &res);
		if ((long)res.a0 != CAM_SCM_EBUSY || ++busy > 30)
			break;
		msleep(30);
	}
	/*
	 * TrustZone parks a call while another is in flight (WAITQ_SLEEP: a1
	 * the wait queue, a2 the call's context) and expects it resumed once
	 * woken. Mainline's qcom_scm wakes on its interrupt; this call cannot
	 * see that, so it resumes on a timer: an early resume parks it again.
	 */
	for (int waits = 0; res.a0 == CAM_SCM_WAITQ_SLEEP && waits < 1000; waits++) {
		unsigned long context = res.a2;

		usleep_range(1000, 2000);
		cam_scm_smc(CAM_SCM_FN_WAITQ_RESUME, 1, context, 0, 0, &res);
	}
	if (res.a0) {
		pr_err("camera: camnoc QoS SCM call (use case %u, %u settings) returned %ld\n",
		       use_case_id, qos_cnt, (long)res.a0);
		ret = -EIO;
	}
	if (payload)
		qcom_tzmem_free(payload);
out:
	mutex_unlock(&cam_scm_lock);
	return ret;
}

void cam_compat_scm_exit(void)
{
	if (cam_scm_pool)
		qcom_tzmem_pool_free(cam_scm_pool);
	cam_scm_pool = NULL;
}
