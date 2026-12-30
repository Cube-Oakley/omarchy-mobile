// SPDX-License-Identifier: GPL-2.0
/*
 * Diagnostic: map one imported dma-buf IO-coherently on the GPU, as stock's
 * KGSL does for OpenCL's CL_MEM_HOST_IOCOHERENT_QCOM external memory.
 *
 * Mainline msm_gem_import() makes every import MSM_BO_WC, so its GPU mapping
 * lacks IOMMU_CACHE and the stock OpenCL adapter has to clean and invalidate
 * whole buffers around every command. The A830 is cached-coherent capable
 * (ADRENO_QUIRK_HAS_CACHED_COHERENT). For a handle on a caller's msm DRM file,
 * before the object's first GPU mapping, this sets MSM_BO_CACHED_COHERENT;
 * msm_gem_prot() then adds IOMMU_CACHE when the handle is mapped.
 *
 * /dev/msm-coherent-import, root only: MCI_SET_COHERENT {drm fd, handle}.
 * Built against the exact running kernel; it has no state and unloads.
 */
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_ioctl.h>
#include "msm_drv.h"
#include "msm_gem.h"

struct mci_request {
	__s32 fd;
	__u32 handle;
};
#define MCI_SET_COHERENT _IOW('M', 0x01, struct mci_request)

static long mci_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct mci_request req;
	struct drm_gem_object *obj;
	struct msm_drm_private *priv;
	struct drm_file *client;
	struct file *drm;
	long ret = 0;

	/* Access is the 0600 root device node; the camera worker runs as root
	 * without capabilities, and this only changes the caller's own handle. */
	if (cmd != MCI_SET_COHERENT)
		return -ENOTTY;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;
	drm = fget(req.fd);
	if (!drm)
		return -EBADF;
	client = drm->private_data;
	if (!S_ISCHR(file_inode(drm)->i_mode) || imajor(file_inode(drm)) != DRM_MAJOR ||
	    !client || !client->minor || strcmp(client->minor->dev->driver->name, "msm")) {
		ret = -EINVAL;
		goto out;
	}
	obj = drm_gem_object_lookup(client, req.handle);
	if (!obj) {
		ret = -ENOENT;
		goto out;
	}
	priv = obj->dev->dev_private;
	msm_gem_lock(obj);
	if (!drm_gem_is_imported(obj) || !priv->has_cached_coherent)
		ret = -EINVAL;
	else if (!list_empty(&obj->gpuva.list))
		ret = -EBUSY;	/* already mapped with its old attributes */
	else
		to_msm_bo(obj)->flags = (to_msm_bo(obj)->flags & ~MSM_BO_CACHE_MASK) |
					MSM_BO_CACHED_COHERENT;
	msm_gem_unlock(obj);
	drm_gem_object_put(obj);
out:
	fput(drm);
	return ret;
}

static const struct file_operations mci_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = mci_ioctl,
};

static struct miscdevice mci_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "msm-coherent-import",
	.fops = &mci_fops,
	.mode = 0600,
};

module_misc_device(mci_device);
MODULE_DESCRIPTION("Diagnostic coherent GPU mapping for imported dma-bufs");
MODULE_LICENSE("GPL");
