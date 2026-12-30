/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Mainline probe: what Qualcomm's camera-kernel (written for the 6.6 GKI)
 * expects of the kernel and 7.x renamed or removed. Force-included.
 */
#ifndef _CAM_MAINLINE_COMPAT_H
#define _CAM_MAINLINE_COMPAT_H
#include <linux/vmalloc.h>
#include <linux/hardirq.h>
#include <linux/timer.h>
#include <linux/gpio.h>
#include <linux/gpio/legacy.h>
#include <linux/i3c/device.h>

#ifndef in_irq
#define in_irq()			in_hardirq()
#endif
#define del_timer_sync(t)		timer_delete_sync(t)
#define del_timer(t)			timer_delete(t)
#ifndef from_timer
#define from_timer(var, timer, field)	timer_container_of(var, timer, field)
#endif

/* The legacy GPIO array helpers (removed): one GPIO at a time. */
struct gpio {
	unsigned int gpio;
	unsigned long flags;
	const char *label;
};

static inline void gpio_free_array(const struct gpio *array, size_t num)
{
	while (num--)
		gpio_free((array++)->gpio);
}

static inline int gpio_request_array(const struct gpio *array, size_t num)
{
	size_t i;
	int err;

	for (i = 0; i < num; i++) {
		err = gpio_request_one(array[i].gpio, array[i].flags, array[i].label);
		if (err) {
			gpio_free_array(array, i);
			return err;
		}
	}
	return 0;
}

/*
 * 6.6's GPIO number base and flag values, for OPLUS's actuator current
 * check (never enabled: is_need_read_current is never set).
 */
#define GPIO_DYNAMIC_BASE		512
#define GPIOF_INIT_LOW			(0 << 1)
#define GPIOF_INIT_HIGH			(1 << 1)

/* I3C private transfers became transfers with a mode. */
#define i3c_priv_xfer			i3c_xfer
#define i3c_device_do_priv_xfers(dev, xfers, n) \
	i3c_device_do_xfers(dev, xfers, n, I3C_SDR)

/* No I3C in this kernel: the drivers register for I2C only. */
#if !IS_ENABLED(CONFIG_I3C)
#define i3c_driver_register_with_owner(drv, owner)	0
#define i3c_driver_unregister(drv)			do { } while (0)
#endif

/* Interrupt descriptors are private: no priority boost for the CCI thread. */
#define irq_to_desc(irq)		((struct irq_desc *)NULL)
#define sched_setscheduler(task, policy, param)	({ sched_set_fifo(task); 0; })
/* OPLUS's request workers ask for SCHED_FIFO priority 1: sched_set_fifo_low. */
#define sched_setscheduler_nocheck(task, policy, param)	\
	({ (void)(param); sched_set_fifo_low(task); 0; })

/* Symbol namespaces are strings since 6.13. */
#define DMA_BUF				"DMA_BUF"

/* dma_buf_attachment lost its dma_map_attrs; the attributes are dropped. */
static unsigned long cam_compat_dma_attrs __maybe_unused;

/* Secure camera (off in this build): the SCM calls it would make. */
#define qcom_scm_smmu_notify_secure_lut(...)	0

static inline int qcom_scm_camera_protect_phy_lanes(bool protect, u64 regmask)
{
	return 0;
}

/* dma_buf_set_name is not exported: the buffers go unnamed. */
#define dma_buf_set_name(dmabuf, name)		0

/* Android's dma-buf flags query: these buffers carry none. */
struct dma_buf;
static inline int dma_buf_get_flags(struct dma_buf *dmabuf, unsigned long *flags)
{
	*flags = 0;
	return 0;
}

/*
 * The camera NoC's QoS goes through TrustZone (compat/cam_compat_scm.c);
 * with CONFIG_SPECTRA_SECURE_CAMNOC_REG_UPDATE cam_compat.h leaves these out.
 */
#define QCOM_SCM_CAMERA_MAX_QOS_CNT	20
struct qcom_scm_camera_qos {
	u32 offset;
	u32 val;
};
int qcom_scm_camera_update_camnoc_qos(uint32_t use_case_id, uint32_t qos_cnt,
				      struct qcom_scm_camera_qos *qos);
void cam_compat_scm_exit(void);

/*
 * The context banks keep the DMA API's domains (stock maps its IO buffers
 * through it); mainline takes fault handlers only on domains drivers own.
 */
#include <linux/iommu.h>
#define iommu_set_fault_handler(domain, handler, token)				\
	do {									\
		if (!iommu_is_dma_domain(domain))				\
			iommu_set_fault_handler(domain, handler, token);	\
	} while (0)

/* Android's in-kernel dma-heap allocation, from compat/cam_compat_heap.c. */
struct dma_heap;
struct dma_heap *dma_heap_find(const char *name);
struct dma_buf *dma_heap_buffer_alloc(struct dma_heap *heap, size_t len,
				      u32 fd_flags, u64 heap_flags);
void dma_heap_put(struct dma_heap *heap);

/* camera.ko's flash triggers on mainline's flash LED (cam_compat_flash.c) */
struct led_trigger;
void cam_compat_flash_event(struct led_trigger *trig, int value);
#endif
