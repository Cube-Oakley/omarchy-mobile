// SPDX-License-Identifier: GPL-2.0-only
/* Read-only diagnostic for the exact probe21 kernel. dma-iommu.c places
 * iova_domain first in iommu_dma_cookie; build only after verifying that
 * source layout. No mappings, DMA limits or allocator state are changed.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/iommu.h>
#include <linux/iova.h>
#include <linux/dma-mapping.h>

static int sample_get(char *buffer, const struct kernel_param *kp)
{
	struct device *dev;
	struct iommu_domain *domain;
	struct iova_domain *iovad;
	struct rb_node *node;
	unsigned long flags, count = 0;
	u64 limit, cursor, used = 0, largest = 0, aligned = 0, granule;
	const u64 alignment = 256ULL << 20;
	bool truncated = false;
	u64 large[32][2];
	unsigned int nlarge = 0, i;
	int length;

	dev = bus_find_device_by_name(&platform_bus_type, NULL,
		"32300000.remoteproc:glink-edge:fastrpc:compute-cb@2");
	if (!dev)
		return -ENODEV;
	domain = iommu_get_domain_for_dev(dev);
	if (!domain || domain->cookie_type != IOMMU_COOKIE_DMA_IOVA || !domain->iova_cookie) {
		put_device(dev);
		return -EINVAL;
	}
	iovad = (struct iova_domain *)domain->iova_cookie;
	limit = min_not_zero(dma_get_mask(dev), dev->bus_dma_limit);
	if (domain->geometry.force_aperture)
		limit = min(limit, (u64)domain->geometry.aperture_end);
	spin_lock_irqsave(&iovad->iova_rbtree_lock, flags);
	granule = iovad->granule;
	cursor = iovad->start_pfn * granule;
	for (node = rb_first(&iovad->rbroot); node; node = rb_next(node)) {
		struct iova *range = rb_entry(node, struct iova, node);
		u64 lo, hi, start;
		if (range == &iovad->anchor || range->pfn_lo > limit / granule)
			break;
		if (++count > 65536) { truncated = true; break; }
		lo = range->pfn_lo * granule;
		hi = min((u64)range->pfn_hi, limit / granule) * granule + granule;
		if (lo > cursor) {
			largest = max(largest, lo - cursor);
			start = ALIGN(cursor, alignment);
			if (lo > start)
				aligned = max(aligned, lo - start);
		}
		used += hi - lo;
		if (hi - lo >= (16ULL << 20) && nlarge < ARRAY_SIZE(large)) {
			large[nlarge][0] = lo;
			large[nlarge++][1] = hi;
		}
		cursor = max(cursor, hi);
	}
	if (!truncated && cursor <= limit) {
		u64 start = ALIGN(cursor, alignment);
		largest = max(largest, limit + 1 - cursor);
		if (start <= limit)
			aligned = max(aligned, limit + 1 - start);
	}
	spin_unlock_irqrestore(&iovad->iova_rbtree_lock, flags);
	put_device(dev);
	length = scnprintf(buffer, PAGE_SIZE,
		"limit=%llu granule=%llu ranges=%lu reserved_bytes=%llu largest_gap=%llu aligned256_gap=%llu truncated=%u\n",
		limit, granule, count, used, largest, aligned, truncated);
	for (i = 0; i < nlarge; ++i)
		length += scnprintf(buffer + length, PAGE_SIZE - length,
			"range=%llx-%llx bytes=%llu\n", large[i][0], large[i][1],
			large[i][1] - large[i][0]);
	return length;
}

static const struct kernel_param_ops sample_ops = { .get = sample_get };
module_param_cb(sample, &sample_ops, NULL, 0400);
static int __init snapshot_init(void) { return 0; }
static void __exit snapshot_exit(void) { }
module_init(snapshot_init);
module_exit(snapshot_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read-only probe21 CDSP IOVA allocation summary");
